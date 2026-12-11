/*
 * N1 cockpit: wheel state over UDP in, CAN out on canA and canB.
 *
 * The message catalog and log entries are in lab6/stm32-common/include/catalog.h
 * and the Raft config in raft_config.h, both shared with the STM32s (build.sh
 * adds that folder to the include path). N1's HB fault is the test button (the
 * wheel's or S5 on the PCB) or a lost wheel link.
 */

#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <net/if.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <arpa/inet.h>
#include <linux/can.h>
#include <pigpio.h>

#include "state.h"
#include "catalog.h"     // CAN IDs, payload layouts, log entries (shared with the STM32s)
#include "raft_config.h" // Raft config (shared with the STM32s)
#include "raftlog.h"     // replicated log and state machine (shared with the STM32s)
#include "raftnode.h"    // Raft agent (shared with the STM32s)
#include "publisher.h"   // cloud mirror (extra credit)

/** Configure this **/
// Wheel UDP in on every interface: the laptop's link and the phone remote
// (lab6/pi/phone, which sends from this Pi to 127.0.0.1)
#define R_PORT 8000

#define REMOTE_HOST "172.26.34.95"
#define S_PORT 8001

//#define REMOTE_HOST "192.168.50.2"

/** **/

// GPIOs (BCM numbers)
#define UDP_RX_GPIO 2
#define CMD_TX_GPIO 3
#define DEG_A_GPIO 13
#define DEG_B_GPIO 19
#define ERR_GPIO 26
#define TEST_BUTTON_GPIO 0 // S5, pulled up on the PCB, press = low. ID_SD: the firmware only uses it at boot
// No LEADER, SYNC or PPS pin on the PCB (GPIO20 is now the J17 LED strip data line)
static const int can_tx_gpio[2] = { 5, 6 }; // CAN_TX_A, CAN_TX_B

#define TICK_MS RAFT_HEARTBEAT_MS // REF goes out on every tick
#define BLINK_TICKS 5     // repeat BLINK every 100 ms
#define HB_TIMEOUT_MS 60  // 3 missed heartbeats
#define RELAY_DETECT_MS 30 // one missed heartbeat, plus margin (same as the STM32 relay)
#define UDP_TIMEOUT_MS 400 // wheel link lost. TODO (team): justify; Wi-Fi gaps exceed 60 ms
#define DOUBLE_PRESS_MS 500
#define DEBOUNCE_US 20000 // a press counts only after the button pin was quiet this long
#define SENSE_TIMEOUT_MS 500 // 5 missed SENSE frames: readings shown as missing
#define TURN_THRESHOLD 30 // blinker cancels after steering past this and back

#define SCALE ((32768 + 99) / 100) // int16 -> -100..100, same as Lab 2

static int can_fd;
static int ifindex[2];

// Shared between threads, under `lock`. Zone index 0 is N2, 1 is N3.
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int64_t last_udp_ms;
static int64_t last_hb_ms[2][2]; // [zone][bus]
static uint8_t zone_fault[2];
static uint8_t zone_reason[2]; // last FAULT reason (FAULT_*) while its HB fault bit is set, for the cloud mirror
static uint8_t zone_buses[2]; // HB byte 2: bit0 = it hears someone on A, bit1 = on B
static bool test_fault;
static int blink_req; // from the paddles
static int last_steer, last_throttle, last_brake; // last wheel/phone packet, for the cloud mirror
static bool last_reverse, last_from_phone;         // phone = sent from this Pi (lab6/pi/phone)
static int16_t sense_milli[2][SENSE_READINGS]; // last SENSE frame per zone, for the cloud mirror
static uint8_t sense_flags[2];
static int64_t last_sense_ms[2];

static atomic_bool inject_bad;

// Global time (Part 6) = local monotonic clock + offset, under `lock`. While
// we follow, each REF from our leader sets the offset (no drift ratio: over
// 20 ms, 100 ppm is 2 us). While we lead it stays as it was, so global time
// carries on without a step.
// Leader reads its clock -> we timestamp the REF: the frame time at 500 kbit/s,
// the same constant as globaltime.c on the STM32s.
#define REF_DELAY_US 270
static int64_t global_offset_us;
static int64_t ref_step_us;  // how far the last REF moved the offset (PPS print)
static int64_t last_ref_ms;  // SYNC: a REF from our leader within HB_TIMEOUT_MS
static uint8_t cycle;        // REF cycle counter, last heard or sent

// Ctrl+C or kill: threads stop touching GPIO, then pigpio is shut down
static atomic_bool quit;

static void on_signal(int sig)
{
  if (quit)
    _exit(1); // second Ctrl+C: give up on the clean shutdown
  quit = true;
}

static void fail(const char *what)
{
  perror(what);
  gpioTerminate(); // never exit without this: pigpio's DMA would keep running
  exit(EXIT_FAILURE);
}

static int64_t now_ms(void)
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec * 1000LL + ts.tv_nsec / 1000000;
}

// CLOCK_MONOTONIC, not wall time: NTP can step the wall clock, which would
// make every follower's clock jump.
static int64_t now_us(void)
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
}

// Current global time in us (Part 6.3). Takes `lock`.
static int64_t global_gettime(void)
{
  pthread_mutex_lock(&lock);
  int64_t offset = global_offset_us;
  pthread_mutex_unlock(&lock);
  return now_us() + offset;
}

static void toggle(int gpio)
{
  gpioWrite(gpio, !gpioRead(gpio));
}

static uint8_t crc8(const uint8_t *data, int len) // polynomial 0x07
{
  uint8_t crc = 0;
  for (int i = 0; i < len; i++) {
    crc ^= data[i];
    for (int b = 0; b < 8; b++)
      crc = (crc & 0x80) ? (crc << 1) ^ 0x07 : crc << 1;
  }
  return crc;
}

// Same frame on A, then B. MSG_DONTWAIT so a bus that is down can't block us.
static void send_both(uint16_t id, const uint8_t data[8])
{
  struct can_frame f = { .can_id = id, .can_dlc = 8 };
  memcpy(f.data, data, 8);

  for (int b = 0; b < 2; b++) {
    struct sockaddr_can addr = { .can_family = AF_CAN, .can_ifindex = ifindex[b] };
    toggle(can_tx_gpio[b]);
    sendto(can_fd, &f, sizeof(f), MSG_DONTWAIT, (struct sockaddr *)&addr, sizeof(addr));
  }
}

// REF (catalog.h): seq, term, cycle, global time in us (5 bytes, little-endian).
// The time is read last, right before sending: anything after it is sync error.
static void send_ref(uint8_t seq, uint8_t term, uint8_t cycle)
{
  uint8_t d[8] = { seq & CAN_SEQ_MASK, term, cycle };
  uint64_t t = global_gettime();
  for (int i = 0; i < 5; i++)
    d[3 + i] = t >> (8 * i);
  send_both(CAN_ID_REF(NODE_COCKPIT), d);
}

// ---- Raft agent (raftnode.c, shared with the STM32s) ----

// Frames arrive on both buses: act on (and relay) the first copy only. Same
// rule as canbus.c on the STM32s: within 100 ms, a seq equal to or up to 8
// behind the last one is the other bus's copy. can_rx thread only.
#define DEDUP_RESET_MS 100
#define RAFT_IDS (CAN_ID_CLIENT(RAFT_N) + 1) // every Raft ID is below this
static struct {
  bool seen;
  uint8_t seq;
  int64_t ms;
} rx_last[CAN_SFF_MASK + 1];

static bool is_new(canid_t id, uint8_t seq, int64_t now)
{
  uint8_t d = (seq - rx_last[id].seq) & CAN_SEQ_MASK;
  if (rx_last[id].seen && (d == 0 || d > 7) && now - rx_last[id].ms <= DEDUP_RESET_MS)
    return false;
  rx_last[id].seen = true;
  rx_last[id].seq = seq;
  rx_last[id].ms = now;
  return true;
}

// What we see of each node (HB_MON), for the Raft agent and for our own
// DEG/ERR/HB. N2/N3 from their HBs; for us, our own fault (in HB_N1, so
// N2/N3 follow) and which buses we hear the others on. Under `lock`.
static void seen_locked(int64_t now, struct node_seen seen[RAFT_N + 1])
{
  bool bus_ok[2] = { false, false };
  for (int z = 0; z < 2; z++) {
    bool a = now - last_hb_ms[z][0] <= HB_TIMEOUT_MS;
    bool b = now - last_hb_ms[z][1] <= HB_TIMEOUT_MS;
    bus_ok[0] |= a;
    bus_ok[1] |= b;
    seen[z + 2] = (struct node_seen){ .up = a || b, .fault = zone_fault[z], .buses = zone_buses[z] };
  }
  bool own_fault = test_fault || now - last_udp_ms > UDP_TIMEOUT_MS || raftnode_log_full();
  seen[NODE_COCKPIT] = (struct node_seen){ .up = true, .fault = own_fault,
                                           .buses = bus_ok[0] | bus_ok[1] << 1 };
}

// Why we are in the error state, e.g. "N3 self-test, N1 no wheel UDP" ("" = no
// error). Only for the cloud mirror. Under `lock`.
static void error_reasons_locked(int64_t now, const struct node_seen seen[RAFT_N + 1],
                                 char *buf, size_t size)
{
  static const char *const why[] = { [FAULT_HB_LOST] = "lost a node", [FAULT_TEST_BUTTON] = "self-test",
                                     [FAULT_BAD_CTRL] = "bad command" };
  size_t len = 0;
  buf[0] = '\0';
  if (test_fault)
    len += snprintf(buf + len, size - len, "N1 self-test, ");
  if (len < size && now - last_udp_ms > UDP_TIMEOUT_MS)
    len += snprintf(buf + len, size - len, "N1 no wheel UDP, ");
  if (len < size && raftnode_log_full())
    len += snprintf(buf + len, size - len, "N1 log full, ");
  for (int n = 2; n <= 3 && len < size; n++) {
    uint8_t r = zone_reason[n - 2];
    if (!seen[n].up)
      len += snprintf(buf + len, size - len, "N%d lost, ", n);
    else if (seen[n].fault)
      len += snprintf(buf + len, size - len, "N%d %s, ", n, r && r <= FAULT_BAD_CTRL ? why[r] : "fault");
  }
  if (len >= 2 && len < size)
    buf[len - 2] = '\0'; // drop the last ", "
}

// REF from our leader: global time is its time plus the frame delay, at rx_us.
// Under `lock`.
static void follow_ref_locked(const uint8_t d[8], int64_t rx_us)
{
  int64_t leader_us = 0;
  for (int i = 0; i < 5; i++)
    leader_us |= (int64_t)d[3 + i] << (8 * i);
  int64_t offset = leader_us + REF_DELAY_US - rx_us;
  ref_step_us = offset - global_offset_us;
  global_offset_us = offset;
  last_ref_ms = rx_us / 1000;
  cycle = d[2];
}

// Run the agent's timed work and send the frames it returns. Called from
// tick() every 20 ms and from can_rx() after every Raft frame. The frames go
// out under `lock` (unlike on the STM32s: our sends never block), so two
// threads can't put one ID's seqs on the bus out of order. Notes print after.
static void raft_poll(void)
{
  static uint8_t tx_seq[RAFT_IDS]; // per ID we send, under `lock`
  struct raft_frame out[RAFT_FRAMES_MAX];
  char notes[384];
  struct node_seen seen[RAFT_N + 1];
  int64_t now = now_ms();

  pthread_mutex_lock(&lock);
  seen_locked(now, seen);
  int count = raftnode_poll(now, seen, out);
  for (int i = 0; i < count; i++) {
    out[i].data[0] = tx_seq[out[i].id]++ & CAN_SEQ_MASK;
    send_both(out[i].id, out[i].data);
  }
  raftnode_notes(notes, sizeof(notes));
  pthread_mutex_unlock(&lock);

  printf("%s", notes);
}

// A Raft frame from N2 or N3, received at rx_us: `from` is its CAN ID minus
// the block's base
static void on_raft_frame(canid_t id, const uint8_t d[8], int64_t rx_us)
{
  pthread_mutex_lock(&lock);
  if (id > CAN_ID_REF(0) && id <= CAN_ID_REF(RAFT_N)) {
    if (raftnode_on_ref(id - CAN_ID_REF(0), d))
      follow_ref_locked(d, rx_us);
  } else if (id > CAN_ID_REQ_VOTE(0) && id <= CAN_ID_REQ_VOTE(RAFT_N))
    raftnode_on_req_vote(id - CAN_ID_REQ_VOTE(0), d);
  else if (id > CAN_ID_VOTE(0) && id <= CAN_ID_VOTE(RAFT_N))
    raftnode_on_vote(id - CAN_ID_VOTE(0), d);
  else if (id > CAN_ID_APPEND(0) && id <= CAN_ID_APPEND(RAFT_N))
    raftnode_on_append(id - CAN_ID_APPEND(0), d);
  else if (id > CAN_ID_APPEND_ACK(0) && id <= CAN_ID_APPEND_ACK(RAFT_N))
    raftnode_on_ack(id - CAN_ID_APPEND_ACK(0), d);
  else if (id > CAN_ID_CLIENT(0) && id <= CAN_ID_CLIENT(RAFT_N))
    raftnode_on_client(id - CAN_ID_CLIENT(0), d);
  pthread_mutex_unlock(&lock);
  raft_poll();
}

// Apply newly committed entries and print them, the same lines on every node.
// The lock is held only to apply; printing happens outside it.
static void print_commits(void)
{
  bool any = false;
  for (;;) {
    pthread_mutex_lock(&lock);
    uint16_t i = log_apply_next();
    uint8_t t = log_term(i), e = log_entry(i);
    bool replayed = raftnode_replayed(i);
    pthread_mutex_unlock(&lock);
    if (i == 0)
      break;
    printf("[N1] COMMIT idx=%d term=%d %s node=%d (0x%02x)%s\n", i, t, entry_name(e),
           ENTRY_NODE(e), e, replayed ? " (replayed)" : "");
    publisher_commit(i, t, e, replayed, global_gettime());
    any = true;
  }

  if (any) {
    char buf[96];
    pthread_mutex_lock(&lock);
    struct network net = get_network();
    pthread_mutex_unlock(&lock);
    network_format(&net, buf, sizeof(buf));
    printf("[N1] NET %s\n", buf);
  }
}

// N2 and N3 have no bus in common: one is silent on A, the other on B. Under `lock`.
static bool split(int64_t now)
{
  bool silent[2][2];
  for (int z = 0; z < 2; z++)
    for (int b = 0; b < 2; b++)
      silent[z][b] = now - last_hb_ms[z][b] > RELAY_DETECT_MS;
  return (silent[0][0] && silent[1][1]) || (silent[0][1] && silent[1][0]);
}

// Routing (Part 5): relay N2 <-> N3 when the committed network says they share
// no bus (the routing table, network_relay()), or when we see it ourselves
// (split()). The local check is needed until the log catches up: see relay.c
// on the STM32s. Returns 0 = off, 1 = network, 2 = local. Under `lock`.
static int route_locked(int64_t now)
{
  struct network net = get_network();
  if (network_relay(&net, NODE_COCKPIT))
    return 1;
  return split(now) ? 2 : 0;
}

// Everything the cloud mirror shows, from tick(). blink is what this tick sent.
static void publish_status(int64_t now, const struct node_seen seen[RAFT_N + 1], int blink)
{
  static const char *const blink_names[] = { [BLINK_OFF] = "off", [BLINK_LEFT] = "left",
                                             [BLINK_RIGHT] = "right", [BLINK_HAZARD] = "hazard" };
  struct pub_status s = { .blink = blink_names[blink], .log_size = RAFT_LOG_SIZE };

  pthread_mutex_lock(&lock);
  struct network n = get_network();
  error_reasons_locked(now, seen, s.errors, sizeof(s.errors));
  s.leader = raftnode_leader();
  s.source = now - last_udp_ms > UDP_TIMEOUT_MS ? "none" : last_from_phone ? "phone" : "wheel";
  s.steer = last_steer;
  s.throttle = last_throttle;
  s.brake = last_brake;
  s.reverse = last_reverse;
  s.term = raftnode_term();
  s.commit_index = log_commit_index();
  s.log_length = log_last_index();
  for (int z = 0; z < 2; z++)
    for (int i = 0; i < SENSE_READINGS; i++)
      if (now - last_sense_ms[z] <= SENSE_TIMEOUT_MS && (sense_flags[z] & SENSE_VALID(i)))
        snprintf(s.sense[z][i], sizeof(s.sense[z][i]), "%d", sense_milli[z][i]);
  pthread_mutex_unlock(&lock);

  network_format(&n, s.network, sizeof(s.network));
  s.global_us = global_gettime();
  publisher_status(&s);
}

// Every 20 ms: REF and APPEND (while leader), HB_TX, HB_MON, FAULT, BLINK_TX.
// Only this thread sends these IDs.
static void *tick(void *arg)
{
  uint8_t seq_hb = 0, seq_blink = 0, seq_fault = 0, seq_ref = 0;
  int sent_blink = -1, ticks = 0, append_ticks = 0, status_ticks = 0;
  bool was_error = false, was_test = false;
  int printed_route = 0; // ROUTE line on change
  bool was_failed[2] = { true, true }; // no FAULT for zones that never started
  struct timespec next;
  clock_gettime(CLOCK_MONOTONIC, &next);

  while (!quit) {
    next.tv_nsec += TICK_MS * 1000000;
    if (next.tv_nsec >= 1000000000) {
      next.tv_nsec -= 1000000000;
      next.tv_sec++;
    }
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);

    // Raft first, so the rest of the tick adds no jitter to REF. Sent in the
    // error state too: leadership and sync don't depend on failure mode.
    pthread_mutex_lock(&lock);
    bool is_leader = raftnode_is_leader();
    uint8_t term = raftnode_term();
    uint8_t ref_cycle = is_leader ? ++cycle : cycle; // continues the old leader's count
    pthread_mutex_unlock(&lock);
    if (is_leader)
      send_ref(seq_ref++, term, ref_cycle);

    int64_t now = now_ms();
    struct node_seen seen[RAFT_N + 1];

    pthread_mutex_lock(&lock);
    seen_locked(now, seen);
    bool test = test_fault;
    int64_t udp_age = now - last_udp_ms;
    // A bus is degraded when we hear no other zone on it
    bool bus_ok[2] = { seen[NODE_COCKPIT].buses & 1, seen[NODE_COCKPIT].buses & 2 };
    bool failed[2] = { !seen[2].up, !seen[3].up };
    bool own_fault = seen[NODE_COCKPIT].fault;
    bool other_fault = seen[2].fault || seen[3].fault;
    bool error = own_fault || other_fault || failed[0] || failed[1];
    int blink = error ? BLINK_HAZARD : blink_req;

    // Raft: the keep-alive APPEND. raft_poll() below does the rest (the
    // leader logs network changes there)
    if (is_leader && ++append_ticks == RAFT_APPEND_MS / RAFT_HEARTBEAT_MS) {
      append_ticks = 0;
      raftnode_keepalive();
    }
    int route = route_locked(now);
    pthread_mutex_unlock(&lock);
    raft_poll();

    if (route != printed_route) {
      printf("[N1] ROUTE relay N2<->N3 %s\n",
             route == 1 ? "on (network)" : route == 2 ? "on (local)" : "off");
      printed_route = route;
    }

    gpioWrite(DEG_A_GPIO, !bus_ok[0]);
    gpioWrite(DEG_B_GPIO, !bus_ok[1]);
    gpioWrite(ERR_GPIO, error);
    if (error != was_error)
      printf("%s: test %d, zone fault %d, N2 lost %d, N3 lost %d, last UDP %lld ms ago\n",
             error ? "ERROR" : "OK", test, other_fault, failed[0], failed[1], (long long)udp_age);
    was_error = error;

    uint8_t hb[8] = { seq_hb++ & CAN_SEQ_MASK, own_fault, bus_ok[0] | bus_ok[1] << 1 };
    send_both(CAN_ID_HB_N1, hb);

    // FAULT once, when a zone is lost or the test button is pressed
    for (int z = 0; z < 2; z++) {
      if (failed[z] && !was_failed[z]) {
        uint8_t f[8] = { seq_fault++ & CAN_SEQ_MASK, z + 2, FAULT_HB_LOST };
        send_both(CAN_ID_FAULT, f);
      }
      was_failed[z] = failed[z];
    }
    if (test && !was_test) {
      uint8_t f[8] = { seq_fault++ & CAN_SEQ_MASK, 1, FAULT_TEST_BUTTON };
      send_both(CAN_ID_FAULT, f);
    }
    was_test = test;

    // State only: the STM32s time the lamps from global time.
    // Send on change, and every 100 ms so a node that missed one catches up.
    bool changed = blink != sent_blink;
    if (changed || ++ticks == BLINK_TICKS) {
      sent_blink = blink;
      ticks = 0;
      uint8_t b[8] = { seq_blink++ & CAN_SEQ_MASK, blink };
      send_both(CAN_ID_BLINK, b);
    }

    // Cloud mirror heartbeat contents (the publisher thread sends it)
    if (++status_ticks == PUB_STATUS_MS / TICK_MS) {
      status_ticks = 0;
      publish_status(now, seen, blink);
    }

    // Last, after every frame of this tick is out
    print_commits();
  }
  return NULL;
}

// Frames N1 sends itself. We hear them back only through a relaying STM32.
static bool from_cockpit(const struct can_frame *f)
{
  canid_t id = f->can_id;
  return id == CAN_ID_CTRL || id == CAN_ID_BLINK || id == CAN_ID_HB_N1 ||
         id == CAN_ID_REF(NODE_COCKPIT) || id == CAN_ID_REQ_VOTE(NODE_COCKPIT) ||
         id == CAN_ID_VOTE(NODE_COCKPIT) || id == CAN_ID_APPEND(NODE_COCKPIT) ||
         id == CAN_ID_APPEND_ACK(NODE_COCKPIT) || id == CAN_ID_CLIENT(NODE_COCKPIT) ||
         (id == CAN_ID_FAULT && f->data[1] == NODE_COCKPIT);
}

// Heartbeats and Raft frames from N2/N3, and FORCE forwarded to the proxy.
// RELAY: while N2 and N3 share no bus, every frame of theirs goes to the other
// bus unchanged (same ID and seq, so receivers dedup), REF, APPEND and votes
// included: an STM32 leader may reach the other STM32 only through us.
static void *can_rx(void *arg)
{
  int udp_fd = socket(AF_INET, SOCK_DGRAM, 0);
  struct sockaddr_in proxy = { .sin_family = AF_INET, .sin_port = htons(S_PORT) };
  proxy.sin_addr.s_addr = inet_addr(REMOTE_HOST);

  while (1) {
    struct can_frame f;
    struct sockaddr_can addr;
    socklen_t len = sizeof(addr);

    if (recvfrom(can_fd, &f, sizeof(f), 0, (struct sockaddr *)&addr, &len) != sizeof(f))
      continue;
    int64_t rx_us = now_us(); // first: REF's receive time
    if (f.can_id & ~CAN_SFF_MASK)
      continue; // extended, RTR or error frame: not in our catalog
    int bus = addr.can_ifindex == ifindex[0] ? 0 : 1;
    bool fresh = is_new(f.can_id, f.data[0] & CAN_SEQ_MASK, rx_us / 1000);

    if (f.can_id == CAN_ID_HB_N2 || f.can_id == CAN_ID_HB_N3) {
      int z = f.can_id - CAN_ID_HB_N2;
      pthread_mutex_lock(&lock);
      last_hb_ms[z][bus] = now_ms();
      zone_fault[z] = f.data[1];
      zone_buses[z] = f.data[2];
      if (!f.data[1])
        zone_reason[z] = 0; // fault over
      pthread_mutex_unlock(&lock);
    } else if (f.can_id == CAN_ID_FAULT && fresh && (f.data[1] == 2 || f.data[1] == 3)) {
      pthread_mutex_lock(&lock);
      zone_reason[f.data[1] - 2] = f.data[2];
      pthread_mutex_unlock(&lock);
    } else if ((f.can_id == CAN_ID_SENSE(NODE_STEERING) || f.can_id == CAN_ID_SENSE(NODE_DRIVE)) && fresh) {
      int z = f.can_id - CAN_ID_SENSE(NODE_STEERING);
      pthread_mutex_lock(&lock);
      for (int i = 0; i < SENSE_READINGS; i++)
        sense_milli[z][i] = (int16_t)(f.data[1 + 2 * i] | f.data[2 + 2 * i] << 8);
      sense_flags[z] = f.data[7];
      last_sense_ms[z] = now_ms();
      pthread_mutex_unlock(&lock);
    } else if (f.can_id == CAN_ID_FORCE && fresh) {
      sendto(udp_fd, &f.data[1], 1, 0, (struct sockaddr *)&proxy, sizeof(proxy));
    } else if (f.can_id < RAFT_IDS && fresh) {
      on_raft_frame(f.can_id, f.data, rx_us);
    }

    if (fresh && !from_cockpit(&f)) {
      pthread_mutex_lock(&lock);
      bool relay = route_locked(now_ms()) != 0;
      pthread_mutex_unlock(&lock);
      if (relay) {
        struct sockaddr_can to = { .can_family = AF_CAN, .can_ifindex = ifindex[!bus] };
        sendto(can_fd, &f, sizeof(f), MSG_DONTWAIT, (struct sockaddr *)&to, sizeof(to));
      }
    }
  }
  return NULL;
}

// Test keys on stdin:
//   Enter       the next CTRL is out of range (bad-input test; X on the wheel does the same)
//   e + Enter   an EVENT for N1, through the Raft client like an STM32 button
// read(), not getchar(): getchar() locks stdin while it waits, and
// gpioTerminate()'s fflush(NULL) would then wait forever for that lock
static void *input(void *arg)
{
  char c, prev = '\n';
  while (read(STDIN_FILENO, &c, 1) == 1) {
    if (c == '\n') {
      if (prev == 'e') {
        pthread_mutex_lock(&lock);
        raftnode_event();
        pthread_mutex_unlock(&lock);
        raft_poll();
      } else {
        inject_bad = true;
      }
    }
    prev = c;
  }
  return NULL;
}

// PPS (Part 6.4): on every whole second of global time, the same print as the
// STM32s (no PPS pin on the PCB). We use no drift ratio (ratio 1, corr 0);
// step is how far the last REF moved our clock (0 while we lead).
static void *pps(void *arg)
{
  while (!quit) {
    pthread_mutex_lock(&lock);
    int64_t offset = global_offset_us;
    pthread_mutex_unlock(&lock);
    int64_t next = ((now_us() + offset) / 1000000 + 1) * 1000000;
    int64_t at = next - offset; // the same instant on CLOCK_MONOTONIC
    struct timespec ts = { .tv_sec = at / 1000000, .tv_nsec = at % 1000000 * 1000 };
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);

    int64_t g = global_gettime(), l = now_us();
    pthread_mutex_lock(&lock);
    bool leading = raftnode_is_leader();
    int64_t step = leading ? 0 : ref_step_us;
    bool synced = leading || now_ms() - last_ref_ms <= HB_TIMEOUT_MS;
    pthread_mutex_unlock(&lock);
    printf("[N1] PPS global=%lld.%06lld local=%lld.%06lld ratio=1.000000 corr=0us step=%lldus%s\n",
           (long long)(g / 1000000), (long long)(g % 1000000),
           (long long)(l / 1000000), (long long)(l % 1000000), (long long)step,
           synced ? "" : " (not synced)");
  }
  return NULL;
}

// Test button, wheel or S5: a single press enters error, a second press
// within DOUBLE_PRESS_MS exits. Caller holds `lock`.
static void test_press_locked(int64_t now)
{
  static int64_t last_press;
  bool double_press = test_fault && now - last_press <= DOUBLE_PRESS_MS;
  test_fault = !double_press;
  last_press = now;
}

// pigpio calls this from its own thread on every edge of S5. Bounces come
// right after an edge, so a falling edge counts only after a quiet pin.
static void on_test_button(int gpio, int level, uint32_t tick)
{
  static uint32_t last_edge;
  bool quiet = tick - last_edge > DEBOUNCE_US;
  last_edge = tick;
  if (level == 0 && quiet) {
    pthread_mutex_lock(&lock);
    test_press_locked(now_ms());
    pthread_mutex_unlock(&lock);
  }
}

int main()
{
  if (gpioInitialise() < 0)
    exit(EXIT_FAILURE);
  gpioSetSignalFunc(SIGINT, on_signal);
  gpioSetSignalFunc(SIGTERM, on_signal);
  const int outputs[] = { UDP_RX_GPIO, CMD_TX_GPIO, DEG_A_GPIO, DEG_B_GPIO, ERR_GPIO,
                          can_tx_gpio[0], can_tx_gpio[1] };
  for (size_t i = 0; i < sizeof(outputs) / sizeof(outputs[0]); i++) {
    gpioSetMode(outputs[i], PI_OUTPUT);
    gpioWrite(outputs[i], PI_LOW);
  }
  gpioSetMode(TEST_BUTTON_GPIO, PI_INPUT);
  gpioSetPullUpDown(TEST_BUTTON_GPIO, PI_PUD_OFF); // the PCB has the pull-up
  gpioSetAlertFunc(TEST_BUTTON_GPIO, on_test_button);

  // ifindex 0 receives from both interfaces; recvfrom says which one
  struct sockaddr_can can_addr = { .can_family = AF_CAN, .can_ifindex = 0 };
  can_fd = socket(PF_CAN, SOCK_RAW, CAN_RAW);
  ifindex[0] = if_nametoindex("canA");
  ifindex[1] = if_nametoindex("canB");
  if (!ifindex[0] || !ifindex[1] ||
      bind(can_fd, (struct sockaddr *)&can_addr, sizeof(can_addr)) < 0)
    fail("can");

  int sockfd = socket(AF_INET, SOCK_DGRAM, 0);
  struct sockaddr_in servaddr = { .sin_family = AF_INET, .sin_port = htons(R_PORT) };
  servaddr.sin_addr.s_addr = htonl(INADDR_ANY);
  if (bind(sockfd, (struct sockaddr *)&servaddr, sizeof(servaddr)) < 0)
    fail("udp");

  // recv() gives up after 100 ms, so the loop sees `quit` even with no UDP
  struct timeval timeout = { .tv_usec = 100000 };
  setsockopt(sockfd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));

  // Before SCHED_FIFO: the publisher thread does network I/O and must keep
  // normal priority, below everything that sends CAN frames.
  publisher_start();

  pthread_t tick_tid, pps_tid, tid;
  // SCHED_FIFO so Linux load can't delay HB_TX/HB_MON long enough to look like
  // a lost zone. Threads created after this inherit it. Below the kernel's IRQ
  // threads (50), which deliver our CAN frames.
  struct sched_param sp = { .sched_priority = 40 };
  if (sched_setscheduler(0, SCHED_FIFO, &sp) < 0)
    perror("SCHED_FIFO");

  // One line with every Raft setting: at checkoff, proof all three nodes match.
  // The STM32s print the same line (errorstate.c); keep the two in step.
  printf("N1 config: N=%d default_leader=%d seed=%d heartbeat_ms=%d append_ms=%d "
         "missed_heartbeats=%d jitter_ms=%d log_size=%d debug=%d\n",
         RAFT_N, RAFT_DEFAULT_LEADER, RAFT_SEED, RAFT_HEARTBEAT_MS, RAFT_APPEND_MS,
         RAFT_MISSED_HEARTBEATS, RAFT_ELECTION_JITTER_MS, RAFT_LOG_SIZE, RAFT_DEBUG);
  raftnode_init(NODE_COCKPIT, now_ms()); // before the threads: they all use it
  printf("N1 boot: term %d, default leader %d\n", raftnode_term(), RAFT_DEFAULT_LEADER);

  pthread_create(&tick_tid, NULL, tick, NULL);
  pthread_create(&pps_tid, NULL, pps, NULL);
  pthread_create(&tid, NULL, can_rx, NULL);
  pthread_create(&tid, NULL, input, NULL);

  char buf[4 + sizeof(DIJOYSTATE2_t)]; // 4-byte packet counter, then the state
  DIJOYSTATE2_t state;
  uint8_t seq_ctrl = 0;
  bool prev_left = false, prev_right = false, prev_test = false, prev_bad = false, turned = false;

  while (!quit) {
    struct sockaddr_in from;
    socklen_t from_len = sizeof(from);
    if (recvfrom(sockfd, buf, sizeof(buf), 0, (struct sockaddr *)&from, &from_len) <= 4)
      continue;
    toggle(UDP_RX_GPIO);
    memcpy(&state, buf + 4, sizeof(state));

    int8_t steer = state.lX / SCALE;
    int8_t throttle = state.lY / SCALE;
    int8_t brake = state.lRz / SCALE;
    bool left = state.rgbButtons[5], right = state.rgbButtons[4], test = state.rgbButtons[1];
    bool reverse = state.rgbButtons[0];
    bool bad = state.rgbButtons[2]; // X: out-of-range test, like Enter on stdin
    int64_t now = now_ms();

    pthread_mutex_lock(&lock);
    last_udp_ms = now;
    last_steer = steer;
    last_throttle = throttle;
    last_brake = brake;
    last_reverse = reverse;
    last_from_phone = from.sin_addr.s_addr == htonl(INADDR_LOOPBACK);

    if (test && !prev_test)
      test_press_locked(now);

    // A paddle starts that side's blinker, or cancels one that is on
    if ((left && !prev_left) || (right && !prev_right)) {
      blink_req = blink_req != BLINK_OFF ? BLINK_OFF : left ? BLINK_LEFT : BLINK_RIGHT;
      turned = false;
    }

    // Self-cancel once the wheel has turned that way and come back
    if ((blink_req == BLINK_LEFT && steer < -TURN_THRESHOLD) ||
        (blink_req == BLINK_RIGHT && steer > TURN_THRESHOLD))
      turned = true;
    if (turned && abs(steer) < TURN_THRESHOLD)
      blink_req = BLINK_OFF;
    pthread_mutex_unlock(&lock);

    prev_left = left;
    prev_right = right;
    prev_test = test;
    if (bad && !prev_bad)
      inject_bad = true; // once per press
    prev_bad = bad;

    int16_t s = atomic_exchange(&inject_bad, false) ? 1000 : steer;
    uint8_t d[8] = { seq_ctrl++ & CAN_SEQ_MASK, s & 0xFF, (uint16_t)s >> 8, throttle, brake,
                     (left ? CTRL_BTN_LEFT : 0) | (right ? CTRL_BTN_RIGHT : 0) |
                     (test ? CTRL_BTN_TEST : 0) | (reverse ? CTRL_BTN_REVERSE : 0) };
    d[6] = crc8(d, 6);
    send_both(CAN_ID_CTRL, d);
    toggle(CMD_TX_GPIO);
  }

  // Stop tick and pps first (pps can take up to ~1 s: it may be waiting for
  // the next second); tick drives the LEDs. Then turn every output off:
  // pigpio leaves pins as they were, so ERR would stay lit after we exit.
  // (can_rx and input only toggle the CAN_TX test points, when they send.)
  pthread_join(tick_tid, NULL);
  pthread_join(pps_tid, NULL);
  for (size_t i = 0; i < sizeof(outputs) / sizeof(outputs[0]); i++)
    gpioWrite(outputs[i], PI_LOW);
  gpioTerminate();
  return 0;
}
