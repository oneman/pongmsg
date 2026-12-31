/* techbryo - ping chat for the Omarchy desktop
 *
 * Incoming ICMPv6 echo requests make noise on pipewire, and those carrying a
 * printable ascii payload are shown as a breaking news banner, read out loud
 * and logged per address. It lives in the tray, with a chat window per address.
 *
 * This file builds two programs:
 *
 *   techbryo          the gui, which needs no privileges
 *   techbryo-capture  built with -DTECHBRYO_CAPTURE, needs CAP_NET_RAW. It
 *                     passes the pings it sees to the gui over a pipe.
 *
 * They are separate because a program with file capabilities runs in secure
 * mode, where glib and pipewire ignore the environment they need to find the
 * session, and because gtk has no business holding network privileges.
 */

#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/icmp6.h>
#include <netinet/in.h>
#include <netinet/ip6.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define TEXT_MAX 4096
#define EXIT_NO_PERMISSION 2

/* What the capture helper writes for each ping, followed by text_len bytes */
typedef struct {
  struct in6_addr src;
  uint32_t ifindex;
  uint32_t size;     /* size of the whole payload */
  uint32_t text_len; /* 0 unless the whole payload is printable ascii */
} PingRecord;

static int all_printable(const char *p, size_t len) {
  for (size_t i = 0; i < len; i++) {
    if (p[i] < 0x20 || p[i] > 0x7e) return 0;
  }
  return len > 0;
}

#ifdef TECHBRYO_CAPTURE

#include <linux/capability.h>
#include <linux/filter.h>
#include <net/ethernet.h>
#include <netpacket/packet.h>
#include <poll.h>
#include <sys/syscall.h>

static uint8_t packet[256 * 1024];

static void handle_packet(const uint8_t *p, size_t len, unsigned int ifindex) {
  PingRecord rec;
  size_t plen;
  uint8_t next;

  if (len < sizeof(struct ip6_hdr) || p[0] >> 4 != 6) return;
  memset(&rec, 0, sizeof(rec));
  plen = (size_t)p[4] << 8 | p[5];
  next = p[6];
  memcpy(&rec.src, p + 8, sizeof(rec.src));
  p += sizeof(struct ip6_hdr);
  len -= sizeof(struct ip6_hdr);
  if (plen > len) return;
  len = plen;

  /* Skip extension headers. Fragmented packets are ignored. */
  while (next == IPPROTO_HOPOPTS || next == IPPROTO_ROUTING
   || next == IPPROTO_DSTOPTS) {
    size_t hlen;
    if (len < 8) return;
    hlen = ((size_t)p[1] + 1) * 8;
    if (hlen > len) return;
    next = p[0];
    p += hlen;
    len -= hlen;
  }

  if (next != IPPROTO_ICMPV6 || len < sizeof(struct icmp6_hdr)) return;
  if (p[0] != ICMP6_ECHO_REQUEST || p[1] != 0) return;
  p += sizeof(struct icmp6_hdr);
  len -= sizeof(struct icmp6_hdr);

  rec.ifindex = ifindex;
  rec.size = (uint32_t)len;
  if (all_printable((const char *)p, len)) {
    rec.text_len = len > TEXT_MAX ? TEXT_MAX : (uint32_t)len;
  }
  if (fwrite(&rec, sizeof(rec), 1, stdout) != 1
   || fwrite(p, 1, rec.text_len, stdout) != rec.text_len
   || fflush(stdout) != 0) {
    exit(1);
  }
}

int main(void) {
  /* Have the kernel drop everything but icmpv6 echo requests, and packets
   * with extension headers, so that busy networks don't wake us up */
  struct sock_filter code[] = {
    BPF_STMT(BPF_LD | BPF_B | BPF_ABS, 6),
    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, IPPROTO_ICMPV6, 3, 0),
    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, IPPROTO_HOPOPTS, 4, 0),
    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, IPPROTO_ROUTING, 3, 0),
    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, IPPROTO_DSTOPTS, 2, 3),
    BPF_STMT(BPF_LD | BPF_B | BPF_ABS, 40),
    BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, ICMP6_ECHO_REQUEST, 0, 1),
    BPF_STMT(BPF_RET | BPF_K, 0xffffffff),
    BPF_STMT(BPF_RET | BPF_K, 0),
  };
  struct sock_fprog prog = { sizeof(code) / sizeof(code[0]), code };
  struct sockaddr_ll any;
  struct __user_cap_header_struct caphdr = { _LINUX_CAPABILITY_VERSION_3, 0 };
  struct __user_cap_data_struct capdata[2];
  struct pollfd fds[2];

  if (isatty(STDOUT_FILENO)) {
    fprintf(stderr, "techbryo-capture is started by techbryo\n");
    return 1;
  }

  /* SOCK_DGRAM strips the link header, so vpn interfaces work as well.
   * Protocol 0 receives nothing until the filter is in place. */
  int fd = socket(AF_PACKET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    int denied = errno == EPERM || errno == EACCES;
    perror("techbryo-capture: socket");
    return denied ? EXIT_NO_PERMISSION : 1;
  }
  memset(&any, 0, sizeof(any));
  any.sll_family = AF_PACKET;
  any.sll_protocol = htons(ETH_P_IPV6);
  if (setsockopt(fd, SOL_SOCKET, SO_ATTACH_FILTER, &prog, sizeof(prog)) < 0
   || bind(fd, (struct sockaddr *)&any, sizeof(any)) < 0) {
    perror("techbryo-capture: socket setup");
    return 1;
  }

  /* The socket is all we needed the privilege for */
  memset(capdata, 0, sizeof(capdata));
  if (syscall(SYS_capset, &caphdr, capdata) < 0) {
    perror("techbryo-capture: capset");
    return 1;
  }

  fds[0].fd = fd;
  fds[0].events = POLLIN;
  fds[1].fd = STDIN_FILENO; /* closes when the gui goes away */
  fds[1].events = POLLIN;

  for (;;) {
    struct sockaddr_ll from;
    socklen_t fromlen = sizeof(from);
    ssize_t n;

    if (poll(fds, 2, -1) < 0) {
      if (errno == EINTR) continue;
      perror("techbryo-capture: poll");
      return 1;
    }
    if (fds[1].revents) return 0;
    if (!fds[0].revents) continue;
    n = recvfrom(fd, packet, sizeof(packet), MSG_DONTWAIT,
     (struct sockaddr *)&from, &fromlen);
    if (n < 0) {
      if (errno == EINTR || errno == EAGAIN || errno == ENETDOWN
       || errno == ENOBUFS) continue;
      perror("techbryo-capture: recvfrom");
      return 1;
    }
    if (from.sll_pkttype == PACKET_OUTGOING
     || from.sll_pkttype == PACKET_OTHERHOST) continue;
    handle_packet(packet, (size_t)n, (unsigned int)from.sll_ifindex);
  }
}

#else /* the gui */

#include <math.h>

#include <gio/gio.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <gtk4-layer-shell.h>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>

#ifndef LIBEXECDIR
#define LIBEXECDIR "/usr/lib/techbryo"
#endif

#define APP_ID "org.techbryo"
#define NAME_MAX_LEN 47
#define PAYLOAD_MAX 280      /* longest payload we send in one ping */
#define ALERT_TEXT_MAX 280   /* longest text on the banner and read out loud */
#define ALERT_QUEUE_MAX 8    /* anyone can ping us, so don't fall far behind */
#define CHATS_MAX 512
#define CHAT_LINES_MAX 2000
#define CHAT_CHARS_MAX (256 * 1024)
#define DEFAULT_LOG_LIMIT 4096
#define IP_LEN (INET6_ADDRSTRLEN + IF_NAMESIZE + 1)

typedef struct {
  char *ip;
  char *name;       /* NULL until the user picks one */
  char last[20];    /* time of the last activity, sorts as a string */
  unsigned int unread;
  GtkTextBuffer *log;
  GtkWidget *row;
  GtkWidget *row_title;
  GtkWidget *row_sub;
  GtkWidget *row_unread;
  GtkWindow *win;   /* NULL unless open */
  GtkWidget *view;
  GtkWidget *scroll;
  GtkWidget *hint;
} Chat;

typedef struct {
  char *ip;
  char *who;
  char *text;
  gboolean named;
} Alert;

static GtkApplication *app;
static gboolean start_hidden;
static GHashTable *chats; /* ip -> Chat */
static GtkTextTagTable *tags;
static GtkWindow *main_win;
static GtkWidget *chat_list;
static GtkWidget *status_label;

static char *data_dir;
static char *log_dir;
static char *names_path;
static char *config_path;

static struct {
  gboolean alerts;
  gboolean sound;
  gboolean speech;
  int log_limit;
  double volume;
  char *speech_command;
} conf = { TRUE, TRUE, TRUE, DEFAULT_LOG_LIMIT, 0.6, NULL };

static int logged;
static char *capture_problem;
static char *sound_problem;
static char *notice;

static void chat_open(Chat *chat);
static void tray_refresh(void);

/* ---- small helpers ---- */

static void now_string(char out[20]) {
  time_t now = time(NULL);
  struct tm tm;
  localtime_r(&now, &tm);
  strftime(out, 20, "%Y-%m-%d %H:%M:%S", &tm);
}

static gboolean parse_ip(const char *text, struct sockaddr_in6 *addr) {
  struct addrinfo hints = { .ai_family = AF_INET6, .ai_socktype = SOCK_DGRAM,
   .ai_flags = AI_NUMERICHOST };
  struct addrinfo *res;
  if (getaddrinfo(text, NULL, &hints, &res) != 0) return FALSE;
  memcpy(addr, res->ai_addr, sizeof(*addr));
  freeaddrinfo(res);
  return TRUE;
}

/* The one spelling of an address used as the key, file name and in exports */
static gboolean format_ip(const struct sockaddr_in6 *addr, char out[IP_LEN]) {
  return getnameinfo((const struct sockaddr *)addr, sizeof(*addr), out, IP_LEN,
   NULL, 0, NI_NUMERICHOST) == 0;
}

static gboolean canonical_ip(const char *text, char out[IP_LEN]) {
  struct sockaddr_in6 addr;
  return parse_ip(text, &addr) && format_ip(&addr, out);
}

static gboolean valid_name(const char *name) {
  size_t len = strlen(name);
  return len <= NAME_MAX_LEN && all_printable(name, len);
}

static const char *chat_title(const Chat *chat) {
  return chat->name ? chat->name : chat->ip;
}

static char *find_speech_program(void) {
  static const char *programs[] = { "espeak-ng", "espeak", "spd-say",
   "festival" };
  for (size_t i = 0; i < G_N_ELEMENTS(programs); i++) {
    char *path = g_find_program_in_path(programs[i]);
    g_free(path);
    if (path) return g_strdup(programs[i]);
  }
  return NULL;
}

static void status_refresh(void) {
  GString *s = g_string_new(capture_problem ? capture_problem
   : "Listening for pings");
  if (sound_problem) g_string_append_printf(s, "\n%s", sound_problem);
  if (conf.speech && !conf.speech_command) {
    char *program = find_speech_program();
    if (!program) {
      g_string_append(s, "\nInstall espeak-ng to have messages read out");
    }
    g_free(program);
  }
  if (logged >= conf.log_limit) {
    g_string_append_printf(s, "\nLog is full at %d messages, no longer saving",
     conf.log_limit);
  }
  if (notice) g_string_append_printf(s, "\n%s", notice);
  if (status_label) gtk_label_set_text(GTK_LABEL(status_label), s->str);
  g_string_free(s, TRUE);
}

G_GNUC_PRINTF(1, 2)
static void set_notice(const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  g_free(notice);
  notice = g_strdup_vprintf(fmt, ap);
  va_end(ap);
  status_refresh();
}

/* ---- settings ---- */

static void config_save(void) {
  GKeyFile *kf = g_key_file_new();
  GError *err = NULL;
  g_key_file_load_from_file(kf, config_path, G_KEY_FILE_KEEP_COMMENTS, NULL);
  g_key_file_set_boolean(kf, "techbryo", "alerts", conf.alerts);
  g_key_file_set_boolean(kf, "techbryo", "sound", conf.sound);
  g_key_file_set_boolean(kf, "techbryo", "speech", conf.speech);
  g_key_file_set_integer(kf, "techbryo", "log_limit", conf.log_limit);
  g_key_file_set_double(kf, "techbryo", "volume", conf.volume);
  if (!g_key_file_save_to_file(kf, config_path, &err)) {
    set_notice("Could not save settings: %s", err->message);
    g_clear_error(&err);
  }
  g_key_file_free(kf);
}

static void config_load(void) {
  GKeyFile *kf = g_key_file_new();
  if (!g_key_file_load_from_file(kf, config_path, G_KEY_FILE_NONE, NULL)) {
    gboolean missing = !g_file_test(config_path, G_FILE_TEST_EXISTS);
    g_key_file_free(kf);
    if (missing) config_save();
    return;
  }
#define LOAD(type, key) do { \
    GError *err = NULL; \
    __typeof__(conf.key) v = g_key_file_get_##type(kf, "techbryo", #key, &err); \
    if (!err) conf.key = v; \
    g_clear_error(&err); \
  } while (0)
  LOAD(boolean, alerts);
  LOAD(boolean, sound);
  LOAD(boolean, speech);
  LOAD(integer, log_limit);
  LOAD(double, volume);
  LOAD(string, speech_command);
#undef LOAD
  if (conf.speech_command && !*conf.speech_command) {
    g_clear_pointer(&conf.speech_command, g_free);
  }
  conf.log_limit = MAX(conf.log_limit, 0);
  conf.volume = CLAMP(conf.volume, 0.0, 1.0);
  g_key_file_free(kf);
}

/* ---- sound ---- */

#define RATE 48000

typedef struct {
  float *samples;
  size_t len;
} Clip;

static Clip clip_ping;
static Clip clip_alert;

/* Everything here is guarded by the lock of the pipewire thread loop */
static struct {
  struct pw_thread_loop *loop;
  struct pw_stream *stream;
  const Clip *clip;
  size_t pos;
  gboolean stopping;
} audio;

static double drum(double t, double freq, double decay) {
  if (t < 0) return 0;
  /* The pitch falls as the skin settles, plus a click from the stick */
  double phase = freq * t + freq * 0.06 * (1 - exp(-t * 30));
  double body = sin(2 * G_PI * phase) * exp(-t * decay);
  double click = (g_random_double() * 2 - 1) * exp(-t * 90) * 0.5;
  return body + click;
}

static double brass(double t, double freq) {
  double v = 0;
  if (t < 0) return 0;
  for (int h = 1; h <= 8; h++) {
    v += sin(2 * G_PI * freq * h * t) / h * exp(-t * h * 0.5);
  }
  return v * MIN(t / 0.03, 1.0) * exp(-t * 2.2);
}

static void render_clips(void) {
  clip_ping.len = RATE * 35 / 100;
  clip_ping.samples = g_new(float, clip_ping.len);
  for (size_t i = 0; i < clip_ping.len; i++) {
    double t = (double)i / RATE;
    double fade = MIN(t / 0.004, 1.0) * exp(-t * 14);
    clip_ping.samples[i] = (float)(0.5 * fade * sin(2 * G_PI * 1175 * t));
  }

  /* bada-BOOM */
  clip_alert.len = RATE * 16 / 10;
  clip_alert.samples = g_new(float, clip_alert.len);
  for (size_t i = 0; i < clip_alert.len; i++) {
    double t = (double)i / RATE;
    double end = MIN((1.6 - t) / 0.2, 1.0);
    double v = drum(t, 110, 14) * 0.7
     + drum(t - 0.14, 98, 14) * 0.8
     + drum(t - 0.32, 52, 3.5) * 1.4
     + (brass(t - 0.32, 293.66) + brass(t - 0.32, 369.99)
      + brass(t - 0.32, 440.0) + brass(t - 0.32, 587.33)) * 0.22;
    clip_alert.samples[i] = (float)(tanh(v) * 0.9 * end);
  }
}

/* Pausing the stream lets the sound card go back to sleep */
static gboolean audio_pause(gpointer data) {
  (void)data;
  pw_thread_loop_lock(audio.loop);
  if (audio.stopping) {
    audio.stopping = FALSE;
    pw_stream_set_active(audio.stream, false);
  }
  pw_thread_loop_unlock(audio.loop);
  return G_SOURCE_REMOVE;
}

static void audio_process(void *data) {
  struct pw_buffer *b = pw_stream_dequeue_buffer(audio.stream);
  struct spa_data *d;
  float *out;
  size_t frames;
  (void)data;

  if (!b) return;
  d = &b->buffer->datas[0];
  out = d->data;
  if (!out) {
    pw_stream_queue_buffer(audio.stream, b);
    return;
  }
  frames = d->maxsize / sizeof(float);
  if (b->requested) frames = MIN(frames, (size_t)b->requested);
  for (size_t i = 0; i < frames; i++) {
    out[i] = 0;
    if (audio.clip && audio.pos < audio.clip->len) {
      out[i] = audio.clip->samples[audio.pos] * (float)conf.volume;
    }
    audio.pos++;
  }
  d->chunk->offset = 0;
  d->chunk->stride = sizeof(float);
  d->chunk->size = (uint32_t)(frames * sizeof(float));
  pw_stream_queue_buffer(audio.stream, b);

  /* A little silence at the end makes sure the clip was heard in full */
  if (audio.clip && audio.pos > audio.clip->len + RATE / 4) {
    audio.clip = NULL;
    audio.stopping = TRUE;
    g_idle_add(audio_pause, NULL);
  }
}

static const struct pw_stream_events audio_events = {
  PW_VERSION_STREAM_EVENTS,
  .process = audio_process,
};

static void audio_init(void) {
  uint8_t buf[1024];
  struct spa_pod_builder builder = SPA_POD_BUILDER_INIT(buf, sizeof(buf));
  struct spa_audio_info_raw info;
  const struct spa_pod *params[1];
  int res = -1;

  render_clips();
  pw_init(NULL, NULL);
  memset(&info, 0, sizeof(info));
  info.format = SPA_AUDIO_FORMAT_F32;
  info.rate = RATE;
  info.channels = 1;
  info.position[0] = SPA_AUDIO_CHANNEL_MONO;
  params[0] = spa_format_audio_raw_build(&builder, SPA_PARAM_EnumFormat, &info);

  audio.loop = pw_thread_loop_new("techbryo-audio", NULL);
  if (audio.loop && pw_thread_loop_start(audio.loop) == 0) {
    pw_thread_loop_lock(audio.loop);
    audio.stream = pw_stream_new_simple(pw_thread_loop_get_loop(audio.loop),
     "techbryo", pw_properties_new(PW_KEY_MEDIA_TYPE, "Audio",
     PW_KEY_MEDIA_CATEGORY, "Playback", PW_KEY_MEDIA_ROLE, "Notification",
     PW_KEY_APP_NAME, "Techbryo", NULL), &audio_events, NULL);
    if (audio.stream) {
      res = pw_stream_connect(audio.stream, PW_DIRECTION_OUTPUT, PW_ID_ANY,
       PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS
       | PW_STREAM_FLAG_INACTIVE, params, 1);
    }
    pw_thread_loop_unlock(audio.loop);
  }
  if (res < 0) {
    sound_problem = g_strdup("No sound: could not connect to pipewire");
    audio.stream = NULL;
  }
}

static void play(const Clip *clip) {
  if (!conf.sound || !audio.stream) return;
  pw_thread_loop_lock(audio.loop);
  /* A plain ping doesn't cut off the big one */
  if (!(clip == &clip_ping && audio.clip == &clip_alert)) {
    audio.clip = clip;
    audio.pos = 0;
    audio.stopping = FALSE;
    pw_stream_set_active(audio.stream, true);
  }
  pw_thread_loop_unlock(audio.loop);
}

/* ---- breaking news: banner, sound, then speech, one at a time ---- */

static GQueue alert_queue = G_QUEUE_INIT;
static Alert *alert_now;
static GtkWindow *alert_win;
static guint alert_hold_timer;
static guint alert_speech_timer;
static guint speech_watchdog;
static GSubprocess *speech;

static void alert_next(void);

static void alert_free(Alert *alert) {
  g_free(alert->ip);
  g_free(alert->who);
  g_free(alert->text);
  g_free(alert);
}

static void alert_finish(void) {
  if (!alert_now || alert_hold_timer || alert_speech_timer || speech) return;
  if (alert_win) gtk_window_destroy(alert_win);
  alert_win = NULL;
  g_clear_pointer(&alert_now, alert_free);
  alert_next();
}

static void speech_done(GObject *source, GAsyncResult *res, gpointer data) {
  (void)data;
  g_subprocess_communicate_utf8_finish(G_SUBPROCESS(source), res, NULL, NULL,
   NULL);
  g_clear_handle_id(&speech_watchdog, g_source_remove);
  g_clear_object(&speech);
  alert_finish();
}

static gboolean speech_overdue(gpointer data) {
  (void)data;
  speech_watchdog = 0;
  if (speech) g_subprocess_force_exit(speech);
  return G_SOURCE_REMOVE;
}

static gboolean speech_start(gpointer data) {
  char *program = NULL;
  char **argv = NULL;
  char *text;
  GError *err = NULL;
  (void)data;

  alert_speech_timer = 0;
  text = g_strdup_printf("Ping from %s. %s\n",
   alert_now->named ? alert_now->who : "unknown", alert_now->text);

  /* The text came off the network, so it never goes near a shell. It's given
   * on stdin, or after a -- for the one program that can't read that. */
  if (conf.speech_command) {
    g_shell_parse_argv(conf.speech_command, NULL, &argv, &err);
  } else if ((program = find_speech_program())) {
    GStrvBuilder *b = g_strv_builder_new();
    g_strv_builder_add(b, program);
    if (strcmp(program, "spd-say") == 0) {
      g_strv_builder_add_many(b, "-w", "--", text, NULL);
    } else if (strcmp(program, "festival") == 0) {
      g_strv_builder_add(b, "--tts");
    } else {
      g_strv_builder_add(b, "--stdin");
    }
    argv = g_strv_builder_end(b);
    g_strv_builder_unref(b);
  }

  if (argv) {
    speech = g_subprocess_newv((const char *const *)argv,
     G_SUBPROCESS_FLAGS_STDIN_PIPE, &err);
  }
  if (speech) {
    g_subprocess_communicate_utf8_async(speech, text, NULL, speech_done, NULL);
    speech_watchdog = g_timeout_add_seconds(60, speech_overdue, NULL);
  }
  if (err) {
    set_notice("Could not read message out: %s", err->message);
    g_clear_error(&err);
  }
  g_strfreev(argv);
  g_free(program);
  g_free(text);
  alert_finish();
  return G_SOURCE_REMOVE;
}

static gboolean alert_held(gpointer data) {
  (void)data;
  alert_hold_timer = 0;
  alert_finish();
  return G_SOURCE_REMOVE;
}

static void alert_clicked(GtkGestureClick *gesture, int n, double x, double y,
 gpointer data) {
  Chat *chat;
  (void)gesture; (void)n; (void)x; (void)y; (void)data;
  if (!alert_now) return;
  chat = g_hash_table_lookup(chats, alert_now->ip);
  if (chat) chat_open(chat);
  g_clear_handle_id(&alert_speech_timer, g_source_remove);
  if (speech) g_subprocess_force_exit(speech);
  /* The banner can't be destroyed from inside its own click handler */
  g_clear_handle_id(&alert_hold_timer, g_source_remove);
  alert_hold_timer = g_idle_add(alert_held, NULL);
}

static GtkWidget *label_new(const char *text, const char *css_class) {
  GtkWidget *label = gtk_label_new(text);
  gtk_label_set_xalign(GTK_LABEL(label), 0);
  gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_END);
  if (css_class) gtk_widget_add_css_class(label, css_class);
  return label;
}

static void alert_show(const Alert *alert) {
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  GtkWidget *breaking = gtk_label_new("BREAKING PING");
  GtkWidget *who = label_new(alert->who, "alert-who");
  GtkWidget *text = label_new(alert->text, "alert-text");
  GtkGesture *click = gtk_gesture_click_new();
  char when[20];
  GtkWidget *clock;

  now_string(when);
  when[16] = '\0';
  clock = gtk_label_new(when + 11);

  alert_win = GTK_WINDOW(gtk_window_new());
  gtk_window_set_application(alert_win, app);
  gtk_window_set_title(alert_win, "Techbryo alert");
  gtk_window_set_decorated(alert_win, FALSE);
  gtk_window_set_default_size(alert_win, 900, -1);
  gtk_widget_add_css_class(GTK_WIDGET(alert_win), "alert");
  if (gtk_layer_is_supported()) {
    gtk_layer_init_for_window(alert_win);
    gtk_layer_set_namespace(alert_win, "techbryo");
    gtk_layer_set_layer(alert_win, GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_keyboard_mode(alert_win, GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    gtk_layer_set_anchor(alert_win, GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor(alert_win, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_layer_set_anchor(alert_win, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    gtk_layer_set_margin(alert_win, GTK_LAYER_SHELL_EDGE_LEFT, 60);
    gtk_layer_set_margin(alert_win, GTK_LAYER_SHELL_EDGE_RIGHT, 60);
    gtk_layer_set_margin(alert_win, GTK_LAYER_SHELL_EDGE_BOTTOM, 60);
  }

  gtk_widget_add_css_class(breaking, "alert-breaking");
  gtk_widget_add_css_class(clock, "alert-clock");
  gtk_widget_add_css_class(top, "alert-top");
  gtk_widget_set_hexpand(who, TRUE);
  gtk_label_set_wrap(GTK_LABEL(text), TRUE);
  gtk_label_set_wrap_mode(GTK_LABEL(text), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_lines(GTK_LABEL(text), 4);
  gtk_box_append(GTK_BOX(top), breaking);
  gtk_box_append(GTK_BOX(top), who);
  gtk_box_append(GTK_BOX(top), clock);
  gtk_box_append(GTK_BOX(box), top);
  gtk_box_append(GTK_BOX(box), text);
  gtk_window_set_child(alert_win, box);
  g_signal_connect(click, "released", G_CALLBACK(alert_clicked), NULL);
  gtk_widget_add_controller(box, GTK_EVENT_CONTROLLER(click));
  gtk_window_present(alert_win);
}

static void alert_next(void) {
  guint hold = 1700;
  if (alert_now) return;
  alert_now = g_queue_pop_head(&alert_queue);
  if (!alert_now) return;
  if (conf.alerts) {
    alert_show(alert_now);
    hold = 5000 + 40 * (guint)strlen(alert_now->text);
  }
  play(&clip_alert);
  alert_hold_timer = g_timeout_add(hold, alert_held, NULL);
  if (conf.speech) {
    alert_speech_timer = g_timeout_add(conf.sound ? 1500 : 100, speech_start,
     NULL);
  }
}

static void alert_add(const Chat *chat, const char *text) {
  Alert *alert;
  if (!conf.alerts && !conf.sound && !conf.speech) return;
  if (g_queue_get_length(&alert_queue) >= ALERT_QUEUE_MAX) return;
  alert = g_new0(Alert, 1);
  alert->ip = g_strdup(chat->ip);
  alert->who = g_strdup(chat_title(chat));
  alert->named = chat->name != NULL;
  alert->text = strlen(text) > ALERT_TEXT_MAX
   ? g_strdup_printf("%.*s...", ALERT_TEXT_MAX, text) : g_strdup(text);
  g_queue_push_tail(&alert_queue, alert);
  alert_next();
}

/* ---- chats ---- */

static void chat_refresh(Chat *chat) {
  char *sub = chat->name ? g_strdup_printf("%s  %s", chat->ip, chat->last)
   : g_strdup(chat->last);
  char *unread = g_strdup_printf("%u", chat->unread);
  gtk_label_set_text(GTK_LABEL(chat->row_title), chat_title(chat));
  gtk_label_set_text(GTK_LABEL(chat->row_sub), sub);
  gtk_label_set_text(GTK_LABEL(chat->row_unread), unread);
  gtk_widget_set_visible(chat->row_unread, chat->unread > 0);
  gtk_list_box_row_changed(GTK_LIST_BOX_ROW(chat->row));
  if (chat->win) {
    char *title = g_strdup_printf("%s - Techbryo", chat_title(chat));
    gtk_window_set_title(chat->win, title);
    g_free(title);
  }
  g_free(sub);
  g_free(unread);
}

static void chat_free(gpointer data) {
  Chat *chat = data;
  gtk_list_box_remove(GTK_LIST_BOX(chat_list), chat->row);
  g_object_unref(chat->log);
  g_free(chat->ip);
  g_free(chat->name);
  g_free(chat);
}

/* Addresses are free on the internet, so forget the stalest unnamed one */
static void chats_make_room(void) {
  GHashTableIter iter;
  gpointer value;
  Chat *oldest = NULL;
  if (g_hash_table_size(chats) < CHATS_MAX) return;
  g_hash_table_iter_init(&iter, chats);
  while (g_hash_table_iter_next(&iter, NULL, &value)) {
    Chat *chat = value;
    if (chat->name || chat->win) continue;
    if (!oldest || strcmp(chat->last, oldest->last) < 0) oldest = chat;
  }
  if (oldest) g_hash_table_remove(chats, oldest->ip);
}

/* ip has to be in canonical form */
static Chat *chat_get(const char *ip) {
  Chat *chat = g_hash_table_lookup(chats, ip);
  GtkWidget *box, *labels;
  GtkTextIter end;
  if (chat) return chat;

  chats_make_room();
  chat = g_new0(Chat, 1);
  chat->ip = g_strdup(ip);
  chat->log = gtk_text_buffer_new(tags);
  gtk_text_buffer_set_enable_undo(chat->log, FALSE);
  gtk_text_buffer_get_end_iter(chat->log, &end);
  gtk_text_buffer_create_mark(chat->log, "end", &end, FALSE);

  box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
  labels = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
  gtk_widget_set_hexpand(labels, TRUE);
  chat->row_title = label_new(NULL, "chat-title");
  chat->row_sub = label_new(NULL, "chat-sub");
  chat->row_unread = gtk_label_new(NULL);
  gtk_widget_add_css_class(chat->row_unread, "unread");
  gtk_widget_set_valign(chat->row_unread, GTK_ALIGN_CENTER);
  gtk_box_append(GTK_BOX(labels), chat->row_title);
  gtk_box_append(GTK_BOX(labels), chat->row_sub);
  gtk_box_append(GTK_BOX(box), labels);
  gtk_box_append(GTK_BOX(box), chat->row_unread);
  chat->row = gtk_list_box_row_new();
  gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(chat->row), box);
  g_object_set_data(G_OBJECT(chat->row), "chat", chat);

  g_hash_table_insert(chats, chat->ip, chat);
  gtk_list_box_append(GTK_LIST_BOX(chat_list), chat->row);
  chat_refresh(chat);
  return chat;
}

static void chat_scroll_to_end(Chat *chat) {
  gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(chat->view),
   gtk_text_buffer_get_mark(chat->log, "end"), 0, FALSE, 0, 1);
}

/* kind is '<' received, '>' sent, or '.' for a ping without a message */
static void chat_append(Chat *chat, const char *when, char kind,
 const char *text) {
  GtkTextIter start, end;
  gboolean follow = FALSE;
  const char *who = kind == '>' ? "me" : chat_title(chat);
  const char *tag = kind == '>' ? "me" : kind == '<' ? "them" : "dim";

  if (chat->win) {
    /* Don't yank the view away from someone reading back */
    GtkAdjustment *adj = gtk_scrolled_window_get_vadjustment(
     GTK_SCROLLED_WINDOW(chat->scroll));
    follow = gtk_adjustment_get_value(adj) + gtk_adjustment_get_page_size(adj)
     >= gtk_adjustment_get_upper(adj) - 40;
  }

  gtk_text_buffer_get_end_iter(chat->log, &end);
  gtk_text_buffer_insert_with_tags_by_name(chat->log, &end, when, -1, "dim",
   NULL);
  gtk_text_buffer_insert(chat->log, &end, "  ", -1);
  gtk_text_buffer_insert_with_tags_by_name(chat->log, &end, who, -1, tag, NULL);
  gtk_text_buffer_insert(chat->log, &end, "  ", -1);
  if (kind == '.') {
    gtk_text_buffer_insert_with_tags_by_name(chat->log, &end, text, -1, "dim",
     NULL);
  } else {
    gtk_text_buffer_insert(chat->log, &end, text, -1);
  }
  gtk_text_buffer_insert(chat->log, &end, "\n", -1);

  while (gtk_text_buffer_get_line_count(chat->log) > CHAT_LINES_MAX
   || gtk_text_buffer_get_char_count(chat->log) > CHAT_CHARS_MAX) {
    gtk_text_buffer_get_start_iter(chat->log, &start);
    end = start;
    if (!gtk_text_iter_forward_line(&end)) break;
    gtk_text_buffer_delete(chat->log, &start, &end);
  }

  g_strlcpy(chat->last, when, sizeof(chat->last));
  if (follow) chat_scroll_to_end(chat);
}

static void log_write(const Chat *chat, const char *when, char kind,
 const char *text) {
  char *file, *path;
  FILE *f;
  gboolean ok = FALSE;
  if (logged >= conf.log_limit) return;
  file = g_strconcat(chat->ip, ".log", NULL);
  path = g_build_filename(log_dir, file, NULL);
  f = g_fopen(path, "ae");
  if (f) {
    ok = fprintf(f, "%s %c %s\n", when, kind, text) > 0;
    if (fclose(f) != 0) ok = FALSE;
  }
  if (!ok) set_notice("Could not write %s: %s", path, g_strerror(errno));
  else if (++logged >= conf.log_limit) status_refresh();
  g_free(file);
  g_free(path);
}

static void logs_load(void) {
  GDir *dir = g_dir_open(log_dir, 0, NULL);
  const char *file;
  if (!dir) return;
  while ((file = g_dir_read_name(dir))) {
    char ip[IP_LEN];
    char *base, *path;
    char *line = NULL;
    size_t cap = 0;
    ssize_t n;
    FILE *f;
    Chat *chat;

    if (!g_str_has_suffix(file, ".log")) continue;
    base = g_strndup(file, strlen(file) - 4);
    /* An address on an interface that's gone doesn't parse, but its log is
     * still there for when the interface is back */
    gboolean ok = canonical_ip(base, ip);
    g_free(base);
    path = g_build_filename(log_dir, file, NULL);
    f = g_fopen(path, "re");
    g_free(path);
    if (!f) continue;
    chat = ok ? chat_get(ip) : NULL;
    while ((n = getline(&line, &cap, f)) > 0) {
      if (line[n - 1] == '\n') line[--n] = '\0';
      logged++;
      if (!chat || n < 23 || !all_printable(line, (size_t)n)) continue;
      if (line[19] != ' ' || line[21] != ' ') continue;
      if (line[20] != '<' && line[20] != '>') continue;
      line[19] = '\0';
      chat_append(chat, line, line[20], line + 22);
    }
    if (chat) chat_refresh(chat);
    free(line);
    fclose(f);
  }
  g_dir_close(dir);
}

/* ---- names, kept in the same name@ip format they are exported in ---- */

static char *names_format(void) {
  GString *s = g_string_new(NULL);
  GHashTableIter iter;
  gpointer value;
  g_hash_table_iter_init(&iter, chats);
  while (g_hash_table_iter_next(&iter, NULL, &value)) {
    Chat *chat = value;
    if (chat->name) g_string_append_printf(s, "%s@%s\n", chat->name, chat->ip);
  }
  return g_string_free(s, FALSE);
}

static void names_save(void) {
  char *text = names_format();
  GError *err = NULL;
  if (!g_file_set_contents(names_path, text, -1, &err)) {
    set_notice("Could not save names: %s", err->message);
    g_clear_error(&err);
  }
  g_free(text);
}

static void names_parse(char *text, int *added, int *skipped) {
  char **lines = g_strsplit(text, "\n", -1);
  *added = *skipped = 0;
  for (char **l = lines; *l; l++) {
    char ip[IP_LEN];
    char *at;
    Chat *chat;
    g_strstrip(*l);
    if (!**l) continue;
    /* A name may have an @ in it, an address can't */
    at = strrchr(*l, '@');
    if (at) *at = '\0';
    if (!at || !valid_name(*l) || !canonical_ip(at + 1, ip)) {
      (*skipped)++;
      continue;
    }
    chat = chat_get(ip);
    g_free(chat->name);
    chat->name = g_strdup(*l);
    chat_refresh(chat);
    (*added)++;
  }
  g_strfreev(lines);
}

static void names_load(void) {
  char *text;
  int added, skipped;
  if (!g_file_get_contents(names_path, &text, NULL, NULL)) return;
  names_parse(text, &added, &skipped);
  g_free(text);
  if (skipped) {
    /* Saving would drop these for good, so keep a copy around */
    char *backup = g_strconcat(names_path, ".bak", NULL);
    if (g_file_get_contents(names_path, &text, NULL, NULL)) {
      g_file_set_contents(backup, text, -1, NULL);
      g_free(text);
    }
    set_notice("%d saved names could not be used, see %s", skipped, backup);
    g_free(backup);
  }
}

static void import_ready(GObject *source, GAsyncResult *res, gpointer data) {
  GFile *file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(source), res, NULL);
  GError *err = NULL;
  char *text;
  int added, skipped;
  (void)data;
  if (!file) return;
  if (g_file_load_contents(file, NULL, &text, NULL, NULL, &err)) {
    names_parse(text, &added, &skipped);
    set_notice("Imported %d names, skipped %d", added, skipped);
    if (added) names_save();
    g_free(text);
  } else {
    set_notice("Could not import: %s", err->message);
    g_clear_error(&err);
  }
  g_object_unref(file);
}

static void export_ready(GObject *source, GAsyncResult *res, gpointer data) {
  GFile *file = gtk_file_dialog_save_finish(GTK_FILE_DIALOG(source), res, NULL);
  GError *err = NULL;
  char *text;
  (void)data;
  if (!file) return;
  text = names_format();
  if (g_file_replace_contents(file, text, strlen(text), NULL, FALSE,
   G_FILE_CREATE_NONE, NULL, NULL, &err)) {
    set_notice("Exported names");
  } else {
    set_notice("Could not export: %s", err->message);
    g_clear_error(&err);
  }
  g_free(text);
  g_object_unref(file);
}

static void import_action(GSimpleAction *action, GVariant *param,
 gpointer data) {
  GtkFileDialog *dialog = gtk_file_dialog_new();
  (void)action; (void)param; (void)data;
  gtk_file_dialog_set_title(dialog, "Import names");
  gtk_file_dialog_open(dialog, main_win, NULL, import_ready, NULL);
  g_object_unref(dialog);
}

static void export_action(GSimpleAction *action, GVariant *param,
 gpointer data) {
  GtkFileDialog *dialog = gtk_file_dialog_new();
  (void)action; (void)param; (void)data;
  gtk_file_dialog_set_title(dialog, "Export names");
  gtk_file_dialog_set_initial_name(dialog, "techbryo-names.txt");
  gtk_file_dialog_save(dialog, main_win, NULL, export_ready, NULL);
  g_object_unref(dialog);
}

/* ---- sending ---- */

/* Returns 0 or an errno */
static int send_ping(const char *ip, const char *payload, size_t len) {
  static uint16_t seq;
  uint8_t out[sizeof(struct icmp6_hdr) + PAYLOAD_MAX];
  struct sockaddr_in6 dest;
  struct icmp6_hdr hdr;
  ssize_t n;
  int err = 0;
  int fd;

  if (!parse_ip(ip, &dest)) return EADDRNOTAVAIL;
  /* A ping socket needs no privileges, and the kernel fills in the id and
   * checksum. Nobody waits for the reply, so it's closed right away. */
  fd = socket(AF_INET6, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK,
   IPPROTO_ICMPV6);
  if (fd < 0) return errno;
  memset(&hdr, 0, sizeof(hdr));
  hdr.icmp6_type = ICMP6_ECHO_REQUEST;
  hdr.icmp6_seq = htons(++seq);
  memcpy(out, &hdr, sizeof(hdr));
  memcpy(out + sizeof(hdr), payload, len);
  do {
    n = sendto(fd, out, sizeof(hdr) + len, 0, (struct sockaddr *)&dest,
     sizeof(dest));
  } while (n < 0 && errno == EINTR);
  if (n < 0) err = errno;
  close(fd);
  return err;
}

static void message_send(GtkEntry *entry, gpointer data) {
  Chat *chat = data;
  char *text = g_strdup(gtk_editable_get_text(GTK_EDITABLE(entry)));
  size_t len = strlen(text);
  size_t off = 0;

  if (len == 0) goto out;
  if (!all_printable(text, len)) {
    gtk_label_set_text(GTK_LABEL(chat->hint),
     "Only printable ascii characters can be sent");
    goto out;
  }
  while (off < len) {
    char when[20];
    size_t n = MIN(len - off, (size_t)PAYLOAD_MAX);
    char *part = g_strndup(text + off, n);
    int err = send_ping(chat->ip, part, n);
    if (err) {
      char *msg = g_strdup_printf("Could not send: %s", g_strerror(err));
      gtk_label_set_text(GTK_LABEL(chat->hint), msg);
      g_free(msg);
      g_free(part);
      break;
    }
    now_string(when);
    chat_append(chat, when, '>', part);
    log_write(chat, when, '>', part);
    g_free(part);
    off += n;
  }
  /* Leave whatever wasn't sent, to try again */
  gtk_editable_set_text(GTK_EDITABLE(entry), text + off);
  if (off >= len) gtk_label_set_text(GTK_LABEL(chat->hint), "");
  chat_scroll_to_end(chat);
  chat_refresh(chat);
out:
  g_free(text);
}

/* ---- chat window ---- */

static void name_apply(GtkEntry *entry, gpointer data) {
  Chat *chat = data;
  char *name = g_strstrip(g_strdup(gtk_editable_get_text(GTK_EDITABLE(entry))));
  if (*name && !valid_name(name)) {
    gtk_label_set_text(GTK_LABEL(chat->hint),
     "Names are up to 47 printable ascii characters");
    g_free(name);
    return;
  }
  g_free(chat->name);
  chat->name = *name ? g_strdup(name) : NULL;
  g_free(name);
  gtk_label_set_text(GTK_LABEL(chat->hint), chat->name ? "Name saved"
   : "Name removed");
  chat_refresh(chat);
  names_save();
}

static void chat_active(GtkWindow *win, GParamSpec *pspec, gpointer data) {
  Chat *chat = data;
  (void)pspec;
  if (!gtk_window_is_active(win) || !chat->unread) return;
  chat->unread = 0;
  chat_refresh(chat);
  tray_refresh();
}

static void chat_closed(GtkWidget *win, gpointer data) {
  Chat *chat = data;
  (void)win;
  chat->win = NULL;
  chat->view = chat->scroll = chat->hint = NULL;
}

static void chat_open(Chat *chat) {
  GtkWidget *box, *top, *name, *ip, *entry;
  if (chat->win) {
    gtk_window_present(chat->win);
    return;
  }

  chat->win = GTK_WINDOW(gtk_application_window_new(app));
  gtk_window_set_default_size(chat->win, 640, 480);
  box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  gtk_widget_add_css_class(box, "page");
  top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);

  name = gtk_entry_new();
  gtk_entry_set_max_length(GTK_ENTRY(name), NAME_MAX_LEN);
  gtk_entry_set_placeholder_text(GTK_ENTRY(name), "Name, then Enter");
  if (chat->name) gtk_editable_set_text(GTK_EDITABLE(name), chat->name);
  gtk_widget_set_hexpand(name, TRUE);
  g_signal_connect(name, "activate", G_CALLBACK(name_apply), chat);
  ip = gtk_label_new(chat->ip);
  gtk_label_set_selectable(GTK_LABEL(ip), TRUE);
  gtk_widget_set_can_focus(ip, FALSE);
  gtk_box_append(GTK_BOX(top), name);
  gtk_box_append(GTK_BOX(top), ip);

  chat->view = gtk_text_view_new_with_buffer(chat->log);
  gtk_text_view_set_editable(GTK_TEXT_VIEW(chat->view), FALSE);
  gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(chat->view), FALSE);
  gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(chat->view),
   GTK_WRAP_WORD_CHAR);
  chat->scroll = gtk_scrolled_window_new();
  gtk_widget_set_vexpand(chat->scroll, TRUE);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(chat->scroll), chat->view);

  entry = gtk_entry_new();
  gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "Message, then Enter");
  g_signal_connect(entry, "activate", G_CALLBACK(message_send), chat);
  chat->hint = label_new(NULL, "chat-sub");

  gtk_box_append(GTK_BOX(box), top);
  gtk_box_append(GTK_BOX(box), chat->scroll);
  gtk_box_append(GTK_BOX(box), entry);
  gtk_box_append(GTK_BOX(box), chat->hint);
  gtk_window_set_child(chat->win, box);
  g_signal_connect(chat->win, "notify::is-active", G_CALLBACK(chat_active),
   chat);
  g_signal_connect(chat->win, "destroy", G_CALLBACK(chat_closed), chat);
  chat_refresh(chat);
  gtk_window_set_focus(chat->win, entry);
  gtk_window_present(chat->win);
  chat_scroll_to_end(chat);
}

/* ---- main window ---- */

static void row_activated(GtkListBox *list, GtkListBoxRow *row, gpointer data) {
  (void)list; (void)data;
  chat_open(g_object_get_data(G_OBJECT(row), "chat"));
}

static int row_compare(GtkListBoxRow *a, GtkListBoxRow *b, gpointer data) {
  Chat *ca = g_object_get_data(G_OBJECT(a), "chat");
  Chat *cb = g_object_get_data(G_OBJECT(b), "chat");
  int order = strcmp(cb->last, ca->last);
  (void)data;
  return order ? order : strcmp(chat_title(ca), chat_title(cb));
}

static void address_entered(GtkEntry *entry, gpointer data) {
  char *text = g_strstrip(g_strdup(gtk_editable_get_text(GTK_EDITABLE(entry))));
  char ip[IP_LEN];
  (void)data;
  if (canonical_ip(text, ip)) {
    gtk_editable_set_text(GTK_EDITABLE(entry), "");
    chat_open(chat_get(ip));
  } else if (*text) {
    set_notice("Not an ipv6 address: %s", text);
  }
  g_free(text);
}

static void main_window_create(void) {
  GtkWidget *header = gtk_header_bar_new();
  GtkWidget *menu_button = gtk_menu_button_new();
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
  GtkWidget *entry = gtk_entry_new();
  GtkWidget *scroll = gtk_scrolled_window_new();
  GtkWidget *empty = gtk_label_new("Nobody has pinged you yet");
  GMenu *menu = g_menu_new();
  GMenu *toggles = g_menu_new();
  GMenu *names = g_menu_new();
  GMenu *quit = g_menu_new();

  g_menu_append(toggles, "Show alerts", "app.alerts");
  g_menu_append(toggles, "Play sounds", "app.sound");
  g_menu_append(toggles, "Read messages out", "app.speech");
  g_menu_append(names, "Import names...", "app.import");
  g_menu_append(names, "Export names...", "app.export");
  g_menu_append(quit, "Quit", "app.quit");
  g_menu_append_section(menu, NULL, G_MENU_MODEL(toggles));
  g_menu_append_section(menu, NULL, G_MENU_MODEL(names));
  g_menu_append_section(menu, NULL, G_MENU_MODEL(quit));
  gtk_menu_button_set_label(GTK_MENU_BUTTON(menu_button), "Menu");
  gtk_menu_button_set_primary(GTK_MENU_BUTTON(menu_button), TRUE);
  gtk_menu_button_set_menu_model(GTK_MENU_BUTTON(menu_button),
   G_MENU_MODEL(menu));
  gtk_header_bar_pack_end(GTK_HEADER_BAR(header), menu_button);
  g_object_unref(toggles);
  g_object_unref(names);
  g_object_unref(quit);
  g_object_unref(menu);

  main_win = GTK_WINDOW(gtk_application_window_new(app));
  gtk_window_set_title(main_win, "Techbryo");
  gtk_window_set_default_size(main_win, 460, 600);
  gtk_window_set_titlebar(main_win, header);
  gtk_window_set_hide_on_close(main_win, TRUE);

  gtk_widget_add_css_class(box, "page");
  gtk_entry_set_placeholder_text(GTK_ENTRY(entry),
   "IPv6 address to chat with, then Enter");
  g_signal_connect(entry, "activate", G_CALLBACK(address_entered), NULL);

  chat_list = gtk_list_box_new();
  gtk_list_box_set_selection_mode(GTK_LIST_BOX(chat_list), GTK_SELECTION_NONE);
  gtk_list_box_set_sort_func(GTK_LIST_BOX(chat_list), row_compare, NULL, NULL);
  gtk_widget_add_css_class(empty, "chat-sub");
  gtk_list_box_set_placeholder(GTK_LIST_BOX(chat_list), empty);
  g_signal_connect(chat_list, "row-activated", G_CALLBACK(row_activated), NULL);
  gtk_widget_set_vexpand(scroll, TRUE);
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER,
   GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), chat_list);

  status_label = gtk_label_new(NULL);
  gtk_label_set_xalign(GTK_LABEL(status_label), 0);
  gtk_label_set_wrap(GTK_LABEL(status_label), TRUE);
  gtk_label_set_wrap_mode(GTK_LABEL(status_label), PANGO_WRAP_WORD_CHAR);
  gtk_label_set_selectable(GTK_LABEL(status_label), TRUE);
  gtk_widget_set_can_focus(status_label, FALSE);
  gtk_widget_add_css_class(status_label, "chat-sub");

  gtk_box_append(GTK_BOX(box), entry);
  gtk_box_append(GTK_BOX(box), scroll);
  gtk_box_append(GTK_BOX(box), status_label);
  gtk_window_set_child(main_win, box);
}

/* ---- receiving ---- */

static GSubprocess *capture;
static PingRecord record;
static char record_text[TEXT_MAX + 1];

static void capture_read(void);

static char *capture_path(void) {
  char *exe = g_file_read_link("/proc/self/exe", NULL);
  if (exe) {
    char *dir = g_path_get_dirname(exe);
    char *path = g_build_filename(dir, "techbryo-capture", NULL);
    g_free(dir);
    g_free(exe);
    if (g_file_test(path, G_FILE_TEST_IS_EXECUTABLE)) return path;
    g_free(path);
  }
  return g_strdup(LIBEXECDIR "/techbryo-capture");
}

static void capture_lost(void) {
  char *path = capture_path();
  g_subprocess_force_exit(capture);
  g_subprocess_wait(capture, NULL, NULL);
  g_free(capture_problem);
  if (g_subprocess_get_if_exited(capture)
   && g_subprocess_get_exit_status(capture) == EXIT_NO_PERMISSION) {
    capture_problem = g_strdup_printf("Not listening. Run this, then open "
     "Techbryo again:\nsudo setcap cap_net_raw+ep %s", path);
  } else {
    capture_problem = g_strdup("Not listening: the capture helper stopped. "
     "Open Techbryo again to restart it.");
  }
  g_clear_object(&capture);
  g_free(path);
  status_refresh();
}

static void ping_received(void) {
  struct sockaddr_in6 addr = { .sin6_family = AF_INET6,
   .sin6_addr = record.src };
  char ip[IP_LEN];
  char when[20];
  Chat *chat;

  if (IN6_IS_ADDR_LINKLOCAL(&record.src)) addr.sin6_scope_id = record.ifindex;
  if (!format_ip(&addr, ip)) return;
  now_string(when);
  chat = chat_get(ip);

  if (record.text_len) {
    char *text = record.size > record.text_len
     ? g_strdup_printf("%s [cut, was %u bytes]", record_text, record.size)
     : g_strdup(record_text);
    chat_append(chat, when, '<', text);
    log_write(chat, when, '<', text);
    if (!chat->win || !gtk_window_is_active(chat->win)) {
      chat->unread++;
      tray_refresh();
    }
    alert_add(chat, text);
    g_free(text);
  } else {
    char *text = g_strdup_printf("ping (%u bytes)", record.size);
    chat_append(chat, when, '.', text);
    g_free(text);
    play(&clip_ping);
  }
  chat_refresh(chat);
}

static void capture_got_text(GObject *source, GAsyncResult *res,
 gpointer data) {
  gsize n = 0;
  (void)data;
  if (!g_input_stream_read_all_finish(G_INPUT_STREAM(source), res, &n, NULL)
   || n != record.text_len) {
    capture_lost();
    return;
  }
  record_text[n] = '\0';
  ping_received();
  capture_read();
}

static void capture_got_record(GObject *source, GAsyncResult *res,
 gpointer data) {
  gsize n = 0;
  (void)data;
  if (!g_input_stream_read_all_finish(G_INPUT_STREAM(source), res, &n, NULL)
   || n != sizeof(record) || record.text_len > TEXT_MAX) {
    capture_lost();
    return;
  }
  if (record.text_len) {
    g_input_stream_read_all_async(G_INPUT_STREAM(source), record_text,
     record.text_len, G_PRIORITY_DEFAULT_IDLE, NULL, capture_got_text, NULL);
  } else {
    ping_received();
    capture_read();
  }
}

/* Below the priority of drawing, so a ping flood can't freeze the windows */
static void capture_read(void) {
  g_input_stream_read_all_async(g_subprocess_get_stdout_pipe(capture), &record,
   sizeof(record), G_PRIORITY_DEFAULT_IDLE, NULL, capture_got_record, NULL);
}

static void capture_start(void) {
  char *path;
  GError *err = NULL;
  if (capture) return;
  path = capture_path();
  g_clear_pointer(&capture_problem, g_free);
  capture = g_subprocess_new(G_SUBPROCESS_FLAGS_STDIN_PIPE
   | G_SUBPROCESS_FLAGS_STDOUT_PIPE, &err, path, NULL);
  if (capture) {
    capture_read();
  } else {
    capture_problem = g_strdup_printf("Not listening: %s", err->message);
    g_clear_error(&err);
  }
  g_free(path);
  status_refresh();
}

/* ---- tray icon, a StatusNotifierItem ---- */

static const char tray_xml[] =
  "<node><interface name='org.kde.StatusNotifierItem'>"
  "<property name='Category' type='s' access='read'/>"
  "<property name='Id' type='s' access='read'/>"
  "<property name='Title' type='s' access='read'/>"
  "<property name='Status' type='s' access='read'/>"
  "<property name='WindowId' type='i' access='read'/>"
  "<property name='IconName' type='s' access='read'/>"
  "<property name='IconPixmap' type='a(iiay)' access='read'/>"
  "<property name='ToolTip' type='(sa(iiay)ss)' access='read'/>"
  "<property name='ItemIsMenu' type='b' access='read'/>"
  "<method name='Activate'><arg type='i' direction='in'/>"
  "<arg type='i' direction='in'/></method>"
  "<method name='SecondaryActivate'><arg type='i' direction='in'/>"
  "<arg type='i' direction='in'/></method>"
  "<method name='ContextMenu'><arg type='i' direction='in'/>"
  "<arg type='i' direction='in'/></method>"
  "<method name='Scroll'><arg type='i' direction='in'/>"
  "<arg type='s' direction='in'/></method>"
  "<signal name='NewIcon'/>"
  "<signal name='NewToolTip'/>"
  "</interface></node>";

static GDBusConnection *bus;
static GdkRGBA theme_fg;

static unsigned int unread_total(void) {
  GHashTableIter iter;
  gpointer value;
  unsigned int total = 0;
  g_hash_table_iter_init(&iter, chats);
  while (g_hash_table_iter_next(&iter, NULL, &value)) {
    total += ((Chat *)value)->unread;
  }
  return total;
}

/* A dot with waves coming off it, red when there's something to read */
static GVariant *tray_pixmap(void) {
  enum { SIZE = 48 };
  cairo_surface_t *surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
   SIZE, SIZE);
  cairo_t *cr = cairo_create(surface);
  GVariantBuilder builder;
  uint8_t *out = g_malloc(SIZE * SIZE * 4);
  const uint8_t *pixels;
  int stride;

  if (unread_total()) cairo_set_source_rgb(cr, 0.9, 0.1, 0.15);
  else cairo_set_source_rgb(cr, theme_fg.red, theme_fg.green, theme_fg.blue);
  cairo_arc(cr, 12, 36, 6, 0, 2 * G_PI);
  cairo_fill(cr);
  cairo_set_line_width(cr, 5);
  cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
  for (int r = 16; r <= 28; r += 12) {
    cairo_new_sub_path(cr);
    cairo_arc(cr, 12, 36, r, -G_PI / 2, 0);
    cairo_stroke(cr);
  }
  cairo_destroy(cr);
  cairo_surface_flush(surface);

  pixels = cairo_image_surface_get_data(surface);
  stride = cairo_image_surface_get_stride(surface);
  for (int y = 0; y < SIZE; y++) {
    for (int x = 0; x < SIZE; x++) {
      uint32_t p;
      uint8_t *o = out + (y * SIZE + x) * 4;
      unsigned int a;
      memcpy(&p, pixels + y * stride + x * 4, 4);
      a = p >> 24;
      /* cairo premultiplies alpha, the tray wants it straight, big endian */
      o[0] = (uint8_t)a;
      for (int c = 0; c < 3; c++) {
        unsigned int v = p >> (16 - 8 * c) & 0xff;
        o[1 + c] = a ? (uint8_t)MIN(v * 255 / a, 255) : 0;
      }
    }
  }
  cairo_surface_destroy(surface);

  g_variant_builder_init(&builder, G_VARIANT_TYPE("a(iiay)"));
  g_variant_builder_add(&builder, "(ii@ay)", SIZE, SIZE,
   g_variant_new_from_data(G_VARIANT_TYPE("ay"), out, SIZE * SIZE * 4, TRUE,
   g_free, out));
  return g_variant_builder_end(&builder);
}

static GVariant *tray_get(GDBusConnection *conn, const char *sender,
 const char *path, const char *iface, const char *prop, GError **error,
 gpointer data) {
  (void)conn; (void)sender; (void)path; (void)iface; (void)error; (void)data;
  if (!strcmp(prop, "Category")) return g_variant_new_string("Communications");
  if (!strcmp(prop, "Id")) return g_variant_new_string("techbryo");
  if (!strcmp(prop, "Title")) return g_variant_new_string("Techbryo");
  if (!strcmp(prop, "Status")) return g_variant_new_string("Active");
  if (!strcmp(prop, "WindowId")) return g_variant_new_int32(0);
  if (!strcmp(prop, "IconName")) return g_variant_new_string("");
  if (!strcmp(prop, "IconPixmap")) return tray_pixmap();
  if (!strcmp(prop, "ItemIsMenu")) return g_variant_new_boolean(FALSE);
  if (!strcmp(prop, "ToolTip")) {
    char *text = g_strdup_printf("%u unread", unread_total());
    GVariant *v = g_variant_new("(s@a(iiay)ss)", "",
     g_variant_new_array(G_VARIANT_TYPE("(iiay)"), NULL, 0), "Techbryo", text);
    g_free(text);
    return v;
  }
  return NULL;
}

static void tray_call(GDBusConnection *conn, const char *sender,
 const char *path, const char *iface, const char *method, GVariant *params,
 GDBusMethodInvocation *invocation, gpointer data) {
  (void)conn; (void)sender; (void)path; (void)iface; (void)params; (void)data;
  if (!strcmp(method, "Activate") || !strcmp(method, "ContextMenu")) {
    g_application_activate(G_APPLICATION(app));
  } else if (!strcmp(method, "SecondaryActivate")) {
    g_action_group_activate_action(G_ACTION_GROUP(app), "sound", NULL);
  }
  g_dbus_method_invocation_return_value(invocation, NULL);
}

static void tray_refresh(void) {
  if (!bus) return;
  g_dbus_connection_emit_signal(bus, NULL, "/StatusNotifierItem",
   "org.kde.StatusNotifierItem", "NewIcon", NULL, NULL);
  g_dbus_connection_emit_signal(bus, NULL, "/StatusNotifierItem",
   "org.kde.StatusNotifierItem", "NewToolTip", NULL, NULL);
}

/* Called again whenever the bar restarts */
static void tray_watcher_appeared(GDBusConnection *conn, const char *name,
 const char *owner, gpointer data) {
  (void)owner; (void)data;
  g_dbus_connection_call(conn, name, "/StatusNotifierWatcher",
   "org.kde.StatusNotifierWatcher", "RegisterStatusNotifierItem",
   g_variant_new("(s)", g_dbus_connection_get_unique_name(conn)), NULL,
   G_DBUS_CALL_FLAGS_NONE, -1, NULL, NULL, NULL);
}

static void tray_init(void) {
  static const GDBusInterfaceVTable vtable = { .method_call = tray_call,
   .get_property = tray_get };
  GDBusNodeInfo *info;
  bus = g_application_get_dbus_connection(G_APPLICATION(app));
  if (!bus) return;
  info = g_dbus_node_info_new_for_xml(tray_xml, NULL);
  g_dbus_connection_register_object(bus, "/StatusNotifierItem",
   info->interfaces[0], &vtable, NULL, NULL, NULL);
  g_dbus_node_info_unref(info);
  g_bus_watch_name_on_connection(bus, "org.kde.StatusNotifierWatcher",
   G_BUS_NAME_WATCHER_FLAGS_NONE, tray_watcher_appeared, NULL, NULL, NULL);
}

/* ---- the omarchy theme ---- */

static GtkCssProvider *css;
static GFileMonitor *theme_monitor;
static guint theme_timer;

static const char css_rules[] =
  "window, .page, textview, textview text, list, list row, headerbar,"
  " popover contents { background: @tb_bg; color: @tb_fg; }"
  "headerbar { box-shadow: none; border-bottom: 1px solid alpha(@tb_fg, .2); }"
  ".page { padding: 12px; }"
  "button, entry { background: alpha(@tb_fg, .08); color: @tb_fg;"
  " border: 1px solid alpha(@tb_fg, .2); border-radius: 0; box-shadow: none; }"
  "entry:focus-within { border-color: @tb_accent; outline: none; }"
  "list row { padding: 8px; border-bottom: 1px solid alpha(@tb_fg, .1); }"
  "list row:hover, list row:focus { background: alpha(@tb_accent, .2); }"
  "textview, textview text { font-family: monospace; }"
  ".chat-title { font-weight: bold; }"
  ".chat-sub { font-size: .85em; opacity: .7; }"
  ".unread { background: #c8102e; color: white; padding: 2px 8px;"
  " font-weight: bold; }"
  "window.alert { background: #0a1f44; color: white;"
  " border-top: 4px solid #c8102e; border-bottom: 4px solid #c8102e; }"
  ".alert-top { background: white; color: #0a1f44; font-weight: bold;"
  " font-size: 18px; }"
  ".alert-breaking { background: #c8102e; color: white; font-size: 24px;"
  " font-weight: 900; padding: 8px 20px;"
  " animation: tb-flash 1s ease-in-out infinite; }"
  ".alert-who { padding: 8px 20px; }"
  ".alert-clock { padding: 8px 20px; }"
  ".alert-text { font-size: 34px; font-weight: 800; padding: 14px 20px; }"
  "@keyframes tb-flash { 50% { background: #7d0a1d; } }";

static char *theme_dir(void) {
  return g_build_filename(g_get_user_state_dir(), "omarchy", "current", NULL);
}

static void theme_load(void) {
  char *dir = theme_dir();
  char *path = g_build_filename(dir, "theme", "colors.toml", NULL);
  GdkRGBA bg, accent;
  char *text = NULL;
  char *bg_s, *fg_s, *accent_s, *all;
  GtkTextTag *tag;

  gdk_rgba_parse(&bg, "#121212");
  gdk_rgba_parse(&theme_fg, "#e0e0e0");
  gdk_rgba_parse(&accent, "#ffd60a");
  if (g_file_get_contents(path, &text, NULL, NULL)) {
    char **lines = g_strsplit(text, "\n", -1);
    for (char **l = lines; *l; l++) {
      char *eq = strchr(*l, '=');
      char *value;
      GdkRGBA color;
      if (!eq) continue;
      *eq = '\0';
      g_strstrip(*l);
      /* Values come quoted, bare, or followed by a comment */
      value = eq + 1 + strspn(eq + 1, " \t\"'");
      value[strcspn(value, " \t\r\"'")] = '\0';
      if (!gdk_rgba_parse(&color, value)) continue;
      if (!strcmp(*l, "background")) bg = color;
      else if (!strcmp(*l, "foreground")) theme_fg = color;
      else if (!strcmp(*l, "accent")) accent = color;
    }
    g_strfreev(lines);
    g_free(text);
  }

  bg_s = gdk_rgba_to_string(&bg);
  fg_s = gdk_rgba_to_string(&theme_fg);
  accent_s = gdk_rgba_to_string(&accent);
  all = g_strdup_printf("@define-color tb_bg %s;\n@define-color tb_fg %s;\n"
   "@define-color tb_accent %s;\n%s", bg_s, fg_s, accent_s, css_rules);
  gtk_css_provider_load_from_string(css, all);
  tag = gtk_text_tag_table_lookup(tags, "them");
  g_object_set(tag, "foreground-rgba", &accent, NULL);
  g_object_set(gtk_settings_get_default(), "gtk-application-prefer-dark-theme",
   bg.red * 0.299 + bg.green * 0.587 + bg.blue * 0.114 < 0.5, NULL);
  g_free(all);
  g_free(bg_s);
  g_free(fg_s);
  g_free(accent_s);
  g_free(path);
  g_free(dir);
}

static gboolean theme_reload(gpointer data) {
  (void)data;
  theme_timer = 0;
  theme_load();
  tray_refresh();
  return G_SOURCE_REMOVE;
}

/* A theme switch replaces several things in a row, so let it settle */
static void theme_changed(GFileMonitor *monitor, GFile *file, GFile *other,
 GFileMonitorEvent event, gpointer data) {
  (void)monitor; (void)file; (void)other; (void)event; (void)data;
  g_clear_handle_id(&theme_timer, g_source_remove);
  theme_timer = g_timeout_add(300, theme_reload, NULL);
}

static void theme_init(void) {
  char *dir = theme_dir();
  GFile *file = g_file_new_for_path(dir);
  GtkTextTag *tag;

  tags = gtk_text_tag_table_new();
  tag = g_object_new(GTK_TYPE_TEXT_TAG, "name", "dim", "foreground", "#888888",
   NULL);
  gtk_text_tag_table_add(tags, tag);
  g_object_unref(tag);
  tag = g_object_new(GTK_TYPE_TEXT_TAG, "name", "me", "weight",
   PANGO_WEIGHT_BOLD, NULL);
  gtk_text_tag_table_add(tags, tag);
  g_object_unref(tag);
  tag = g_object_new(GTK_TYPE_TEXT_TAG, "name", "them", "weight",
   PANGO_WEIGHT_BOLD, NULL);
  gtk_text_tag_table_add(tags, tag);
  g_object_unref(tag);

  css = gtk_css_provider_new();
  gtk_style_context_add_provider_for_display(gdk_display_get_default(),
   GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_USER + 1);
  theme_load();
  theme_monitor = g_file_monitor_directory(file, G_FILE_MONITOR_WATCH_MOVES,
   NULL, NULL);
  if (theme_monitor) {
    g_signal_connect(theme_monitor, "changed", G_CALLBACK(theme_changed), NULL);
  }
  g_object_unref(file);
  g_free(dir);
}

/* ---- application ---- */

static void toggle_action(GSimpleAction *action, GVariant *param,
 gpointer data) {
  gboolean *setting = data;
  (void)param;
  *setting = !*setting;
  g_simple_action_set_state(action, g_variant_new_boolean(*setting));
  config_save();
  status_refresh();
}

static void quit_action(GSimpleAction *action, GVariant *param, gpointer data) {
  (void)action; (void)param; (void)data;
  g_application_quit(G_APPLICATION(app));
}

static void add_toggle(const char *name, gboolean *setting) {
  GSimpleAction *action = g_simple_action_new_stateful(name, NULL,
   g_variant_new_boolean(*setting));
  g_signal_connect(action, "activate", G_CALLBACK(toggle_action), setting);
  g_action_map_add_action(G_ACTION_MAP(app), G_ACTION(action));
  g_object_unref(action);
}

static void app_startup(GApplication *gapp, gpointer data) {
  static const GActionEntry actions[] = {
    { .name = "import", .activate = import_action },
    { .name = "export", .activate = export_action },
    { .name = "quit", .activate = quit_action },
  };
  static const char *quit_keys[] = { "<Control>q", NULL };
  static const char *close_keys[] = { "<Control>w", NULL };
  char *config_dir = g_build_filename(g_get_user_config_dir(), "techbryo",
   NULL);
  (void)data;

  data_dir = g_build_filename(g_get_user_data_dir(), "techbryo", NULL);
  log_dir = g_build_filename(data_dir, "logs", NULL);
  names_path = g_build_filename(data_dir, "names", NULL);
  config_path = g_build_filename(config_dir, "config.ini", NULL);
  g_mkdir_with_parents(config_dir, 0700);
  g_mkdir_with_parents(log_dir, 0700);
  g_free(config_dir);
  config_load();

  g_action_map_add_action_entries(G_ACTION_MAP(app), actions,
   G_N_ELEMENTS(actions), NULL);
  add_toggle("alerts", &conf.alerts);
  add_toggle("sound", &conf.sound);
  add_toggle("speech", &conf.speech);
  gtk_application_set_accels_for_action(app, "app.quit", quit_keys);
  gtk_application_set_accels_for_action(app, "window.close", close_keys);

  chats = g_hash_table_new_full(g_str_hash, g_str_equal, NULL, chat_free);
  theme_init();
  main_window_create();
  names_load();
  logs_load();
  audio_init();
  tray_init();
  capture_start();
  g_application_hold(gapp); /* stay in the tray without any windows */
}

static void app_activate(GApplication *gapp, gpointer data) {
  (void)gapp; (void)data;
  capture_start();
  if (start_hidden) {
    start_hidden = FALSE;
    return;
  }
  gtk_window_present(main_win);
}

static int app_options(GApplication *gapp, GVariantDict *options,
 gpointer data) {
  (void)data;
  if (!g_variant_dict_contains(options, "hidden")) return -1;
  start_hidden = TRUE;
  /* When it's already running there is nothing left to do */
  if (g_application_register(gapp, NULL, NULL)
   && g_application_get_is_remote(gapp)) return 0;
  return -1;
}

int main(int argc, char **argv) {
  int status;
  app = gtk_application_new(APP_ID, G_APPLICATION_DEFAULT_FLAGS);
  g_set_application_name("Techbryo");
  g_application_add_main_option(G_APPLICATION(app), "hidden", 0,
   G_OPTION_FLAG_NONE, G_OPTION_ARG_NONE, "Start in the tray", NULL);
  g_signal_connect(app, "handle-local-options", G_CALLBACK(app_options), NULL);
  g_signal_connect(app, "startup", G_CALLBACK(app_startup), NULL);
  g_signal_connect(app, "activate", G_CALLBACK(app_activate), NULL);
  status = g_application_run(G_APPLICATION(app), argc, argv);
  if (audio.loop) pw_thread_loop_stop(audio.loop);
  return status;
}

#endif
