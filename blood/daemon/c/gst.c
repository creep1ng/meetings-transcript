// GStreamer for Blood: its messages, structures and GObject values are only reachable from C.
//
// GStreamer never gives back its plugins and their memory. So every pipeline runs in a process of its
// own, `actasd --capture`, that ends with it. It also closes the files if the daemon dies, and the
// daemon survives a plugin that crashes. A process that has called `actas_gst_init` (the child
// itself, and the tests) runs the pipelines in place.
#define _GNU_SOURCE
#include <gst/gst.h>
#include <errno.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static size_t copy(char *dst, size_t cap, const char *src) {
    size_t n = strnlen(src, cap);
    memcpy(dst, src, n);
    return n;
}

bool actas_gst_init(void) { return gst_init_check(nullptr, nullptr, nullptr); }

static bool has(const char *element) {
    GstElementFactory *f = gst_element_factory_find(element);
    if (f) gst_object_unref(f);
    return f;
}

// The time of GStreamer's system clock, which is the same in every process.
uint64_t actas_gst_now(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * (uint64_t)1000000000 + t.tv_nsec;
}

// Builds a pipeline on the system clock. Two pipelines with the same `base` share a time line. On
// failure returns null and leaves the reason in `err`.
static GstElement *build(const char *desc, GstClockTime base, char *err, size_t cap, size_t *err_len) {
    GError *e = nullptr;
    GstElement *p = gst_parse_launch(desc, &e);
    if (e) {
        *err_len = copy(err, cap, e->message);
        g_error_free(e);
        if (p) gst_object_unref(gst_object_ref_sink(p));
        return nullptr;
    }
    gst_object_ref_sink(p);
    GstClock *clock = gst_system_clock_obtain();
    gst_pipeline_use_clock(GST_PIPELINE(p), clock);
    gst_object_unref(clock);
    gst_element_set_start_time(p, GST_CLOCK_TIME_NONE);
    gst_element_set_base_time(p, base);
    return p;
}

static bool play(GstElement *p, bool playing) {
    return gst_element_set_state(p, playing ? GST_STATE_PLAYING : GST_STATE_PAUSED) != GST_STATE_CHANGE_FAILURE;
}

static void finish(GstElement *p) { gst_element_send_event(p, gst_event_new_eos()); }

static void discard(GstElement *p) {
    gst_element_set_state(p, GST_STATE_NULL);
    gst_object_unref(p);
}

static int64_t running_ms(GstElement *p) {
    GstClockTime t = gst_element_get_current_running_time(p);
    return GST_CLOCK_TIME_IS_VALID(t) ? (int64_t)GST_TIME_AS_MSECONDS(t) : 0;
}

static double peak_db(const GstStructure *s) {
    double db = -200;
    const GValue *peak = gst_structure_get_value(s, "peak");
    G_GNUC_BEGIN_IGNORE_DEPRECATIONS
    const GValueArray *a = peak ? g_value_get_boxed(peak) : nullptr;
    for (guint i = 0; a && i < a->n_values; i++) db = MAX(db, g_value_get_double(&a->values[i]));
    G_GNUC_END_IGNORE_DEPRECATIONS
    return db;
}

// Drains the bus, waiting up to `timeout_ms` for the end. Leaves the highest peak levels (dB) of the
// elements whose name starts with `mic` and of the others. Returns 0 while it runs, 1 at the end of
// the stream and 2 on failure, with the reason in `err`.
static int drain(GstElement *p, uint32_t timeout_ms, double *mic, double *system, char *err, size_t cap,
                 size_t *err_len) {
    GstBus *bus = gst_element_get_bus(p);
    const gint64 deadline = g_get_monotonic_time() + timeout_ms * (gint64)1000;
    GstMessage *m;
    int state = 0;
    while (!state && (m = gst_bus_timed_pop_filtered(bus, MAX(deadline - g_get_monotonic_time(), 0) * GST_USECOND,
                                                     GST_MESSAGE_ELEMENT | GST_MESSAGE_ERROR | GST_MESSAGE_EOS))) {
        const char *name = GST_MESSAGE_SRC_NAME(m);
        const GstStructure *s = gst_message_get_structure(m);
        if (GST_MESSAGE_TYPE(m) == GST_MESSAGE_EOS) state = 1;
        else if (GST_MESSAGE_TYPE(m) == GST_MESSAGE_ERROR) {
            GError *e = nullptr;
            gst_message_parse_error(m, &e, nullptr);
            char *text = g_strdup_printf("%s: %s", name, e->message);
            *err_len = copy(err, cap, text);
            g_free(text);
            g_error_free(e);
            state = 2;
        } else if (s && gst_structure_has_name(s, "level")) {
            double *loudest = g_str_has_prefix(name, "mic") ? mic : system;
            *loudest = fmax(*loudest, peak_db(s)); // NaN, the initial value, loses.
        }
        gst_message_unref(m);
    }
    gst_object_unref(bus);
    return state;
}

// ---------- the capture process ----------

typedef enum { HAS, BUILD, PLAY, FINISH, FREE, RUNNING, POLL } Op;

// A request; the name of an element or the description of a pipeline follows.
typedef struct {
    Op op;
    uint64_t arg;
} Ask;

typedef struct {
    int64_t value;
    double mic, system;
    size_t text_len;
    char text[512];
} Answer;

// A pipeline here, or the socket of the process that has it.
typedef struct {
    GstElement *pipeline;
    bool ending;
    int fd;
    pid_t pid;
    int64_t last_ms;
} Capture;

static const Answer NOTHING = {.mic = NAN, .system = NAN};

static Answer run(Capture *c, Ask q, const char *text) {
    Answer a = NOTHING;
    switch (q.op) {
    case HAS: a.value = has(text); break;
    case BUILD:
        c->pipeline = build(text, q.arg, a.text, sizeof a.text, &a.text_len);
        a.value = c->pipeline != nullptr;
        break;
    case PLAY: a.value = play(c->pipeline, q.arg); break;
    case FINISH:
        c->ending = true;
        finish(c->pipeline);
        break;
    case FREE:
        discard(c->pipeline);
        c->pipeline = nullptr;
        break;
    case RUNNING: a.value = running_ms(c->pipeline); break;
    case POLL: a.value = drain(c->pipeline, q.arg, &a.mic, &a.system, a.text, sizeof a.text, &a.text_len); break;
    }
    return a;
}

// Serves the daemon on standard input until it closes it. Returns the exit status.
int actas_gst_serve(void) {
    Capture c = {.fd = -1};
    Answer a;
    if (!actas_gst_init()) return 1;
    for (;;) {
        ssize_t n = recv(STDIN_FILENO, nullptr, 0, MSG_PEEK | MSG_TRUNC);
        if (n < 0 && errno == EINTR) continue;
        if (n < (ssize_t)sizeof(Ask)) break;
        char *buf = g_malloc0(n + 1);
        Ask q;
        recv(STDIN_FILENO, buf, n, 0);
        memcpy(&q, buf, sizeof q);
        a = run(&c, q, buf + sizeof q);
        g_free(buf);
        if (send(STDIN_FILENO, &a, sizeof a, MSG_NOSIGNAL) < 0) break;
    }
    if (c.pipeline) { // The daemon died.
        if (!c.ending) {
            play(c.pipeline, true);
            finish(c.pipeline);
        }
        drain(c.pipeline, 10000, &a.mic, &a.system, a.text, sizeof a.text, &a.text_len);
        discard(c.pipeline);
    }
    return 0;
}

static void leave(Capture *c) {
    if (c->fd < 0) return;
    close(c->fd);
    c->fd = -1;
    while (waitpid(c->pid, nullptr, 0) < 0 && errno == EINTR) {}
}

// Starts the process; it inherits `pass`, unless it is -1. Stopping the service signals the whole
// group, so the child ignores that and ends with its socket, once the files are closed.
static bool enter(Capture *c, int pass) {
    extern char **environ;
    char *argv[] = {"actasd", "--capture", nullptr};
    int ends[2];
    *c = (Capture){.fd = -1};
    if (gst_is_initialized()) return true;
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, ends)) return false;
    posix_spawn_file_actions_t files;
    posix_spawnattr_t attr;
    sigset_t held;
    sigemptyset(&held);
    sigaddset(&held, SIGTERM);
    sigaddset(&held, SIGINT);
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_adddup2(&files, ends[1], STDIN_FILENO);
    if (pass >= 0) posix_spawn_file_actions_adddup2(&files, pass, pass); // Clears close-on-exec.
    posix_spawnattr_init(&attr);
    posix_spawnattr_setsigmask(&attr, &held);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK);
    bool ok = !posix_spawn(&c->pid, "/proc/self/exe", &files, &attr, argv, environ);
    posix_spawnattr_destroy(&attr);
    posix_spawn_file_actions_destroy(&files);
    close(ends[1]);
    if (ok) c->fd = ends[0];
    else close(ends[0]);
    return ok;
}

// A process that dies, or does not answer in five seconds, is given up: everything fails from then on.
static Answer ask(Capture *c, Op op, uint64_t arg, const char *text) {
    Ask q = {op, arg};
    if (c->pipeline || (op <= BUILD && gst_is_initialized())) return run(c, q, text);
    if (c->fd >= 0) {
        struct iovec parts[] = {{&q, sizeof q}, {(void *)text, strlen(text)}};
        struct msghdr m = {.msg_iov = parts, .msg_iovlen = 2};
        struct pollfd p = {.fd = c->fd, .events = POLLIN};
        Answer a;
        int ready = -1;
        if (sendmsg(c->fd, &m, MSG_NOSIGNAL) >= 0)
            while ((ready = poll(&p, 1, 5000 + (op == POLL ? (int)arg : 0))) < 0 && errno == EINTR) {}
        if (ready > 0 && recv(c->fd, &a, sizeof a, 0) == sizeof a) return a;
        kill(c->pid, SIGKILL);
        leave(c);
    }
    Answer a = NOTHING;
    if (op == POLL) a.value = 2;
    a.text_len = copy(a.text, sizeof a.text, "el proceso de captura terminó");
    return a;
}

bool actas_gst_has(const char *element) {
    Capture c;
    bool found = enter(&c, -1) && ask(&c, HAS, 0, element).value;
    leave(&c);
    return found;
}

Capture *actas_gst_build(const char *desc, uint64_t base, int pass, char *err, size_t cap, size_t *err_len) {
    Capture *c = g_new0(Capture, 1);
    Answer a = NOTHING;
    if (enter(c, pass)) a = ask(c, BUILD, base, desc);
    else a.text_len = copy(a.text, sizeof a.text, "no se pudo iniciar el proceso de captura");
    if (a.value) return c;
    *err_len = copy(err, cap, a.text);
    leave(c);
    g_free(c);
    return nullptr;
}

bool actas_gst_play(Capture *c, bool playing) { return ask(c, PLAY, playing, "").value; }

// End of stream, so that muxers and WAV headers are finished.
void actas_gst_finish(Capture *c) { ask(c, FINISH, 0, ""); }

void actas_gst_free(Capture *c) {
    ask(c, FREE, 0, "");
    leave(c);
    g_free(c);
}

// The last known time if the process died.
int64_t actas_gst_running_ms(Capture *c) { return c->last_ms = MAX(c->last_ms, ask(c, RUNNING, 0, "").value); }

int actas_gst_poll(Capture *c, uint32_t timeout_ms, double *mic, double *system, char *err, size_t cap, size_t *err_len) {
    Answer a = ask(c, POLL, timeout_ms, "");
    *mic = fmax(*mic, a.mic);
    *system = fmax(*system, a.system);
    *err_len = copy(err, cap, a.text);
    return a.value;
}
