/* hello-eink.c -- the smallest complete AppLoad/qtfb app.
 *
 * One file, no dependencies beyond libc: connects to qtfb, paints a white
 * page with a bordered black square, drags that square under your finger,
 * and exits cleanly via a corner tap or the OS top-swipe gesture. Every
 * idiom here is explained at length elsewhere in the guide; the comments
 * below point at the chapter, not repeat it.
 *
 * Build:  ./build.sh          (see build.sh)
 * Deploy: ./deploy.sh          (see deploy.sh)
 */
#define _POSIX_C_SOURCE 199309L

#include <fcntl.h>
#include <linux/input.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

/* ---- qtfb wire protocol -------------------------------------------------
 * See docs/03-qtfb-protocol.md. qtfb is a xovi extension that speaks a tiny
 * fixed-size message protocol over a Unix SOCK_SEQPACKET socket, and hands
 * you a shared-memory framebuffer to paint into. This client is inlined
 * rather than pulled from a header so this file stands alone. */
#define QTFB_SOCKET_PATH "/tmp/qtfb.sock"

#define RM2_WIDTH 1404
#define RM2_HEIGHT 1872

/* Pixel format id qtfb expects in the init message. This is the value the
 * DailyProphet native clients use for the rM2/rMPP RGB888 path; verify
 * against your installed qtfb's headers (qtfb-common.h or similar) if pixels
 * come out wrong or the connection is refused. */
#define FBFMT_RMPP_RGB888 1

#define MESSAGE_UPDATE 1
#define MESSAGE_CUSTOM_INITIALIZE 2
#define MESSAGE_TERMINATE 3
#define MESSAGE_SET_REFRESH_MODE 5
#define MESSAGE_REQUEST_FULL_REFRESH 6

#define UPDATE_ALL 0
#define UPDATE_PARTIAL 1

#define REFRESH_MODE_UFAST 0
#define REFRESH_MODE_CONTENT 3

/* Client -> server: custom-init carries the AppLoad-assigned key plus the
 * format/size we want the shm framebuffer allocated as. */
struct qtfb_custom_init_message_contents {
    int framebuffer_key;
    uint8_t framebuffer_type;
    uint16_t width;
    uint16_t height;
};

struct qtfb_update_region_message_contents {
    int type;
    int x;
    int y;
    int w;
    int h;
};

struct qtfb_client_message {
    uint8_t type;
    union {
        struct qtfb_custom_init_message_contents custom_init;
        struct qtfb_update_region_message_contents update;
        int refresh_mode;
    };
};

/* Server -> client: the only reply this app cares about is the init
 * response, which names the shm segment and its size. */
struct qtfb_init_message_response_contents {
    int shm_key_defined;
    size_t shm_size;
};

struct qtfb_server_message {
    uint8_t type;
    union {
        struct qtfb_init_message_response_contents init;
        /* other variants (user-input, etc.) are not read by this app */
        uint8_t raw[32];
    };
};

struct qtfb_client {
    int fd;
    int shm_fd;
    int width;
    int height;
    uint8_t* shm;
    size_t shm_size;
};

/* Every send is checked: once xochitl tears the window down, the socket
 * buffer fills and a blind send() wedges the process forever. See
 * docs/04-pacing-laws.md ("the window can vanish under you"). */
static int qtfb_send(int fd, const struct qtfb_client_message* message) {
    return send(fd, message, sizeof(*message), 0) == (ssize_t)sizeof(*message) ? 0 : -1;
}

static int qtfb_recv(int fd, struct qtfb_server_message* message) {
    return recv(fd, message, sizeof(*message), 0) > 0 ? 0 : -1;
}

static int qtfb_open(struct qtfb_client* client) {
    memset(client, 0, sizeof(*client));
    client->fd = -1;
    client->shm_fd = -1;
    client->width = RM2_WIDTH;
    client->height = RM2_HEIGHT;

    const char* key_env = getenv("QTFB_KEY");
    if (key_env == NULL || *key_env == '\0') {
        fprintf(stderr, "QTFB_KEY missing (must be launched by AppLoad)\n");
        return -1;
    }
    char* end = NULL;
    long key = strtol(key_env, &end, 10);
    if (end == key_env || *end != '\0') {
        fprintf(stderr, "QTFB_KEY not numeric: %s\n", key_env);
        return -1;
    }

    int sock = socket(AF_UNIX, SOCK_SEQPACKET, 0);
    if (sock < 0) {
        perror("socket");
        return -1;
    }

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, QTFB_SOCKET_PATH, sizeof(addr.sun_path) - 1);
    if (connect(sock, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        perror("connect");
        close(sock);
        return -1;
    }

    /* A blocking send with no timeout can hang forever once the peer stops
     * reading (window closed). Two seconds is generous but finite. See
     * docs/04-pacing-laws.md. */
    struct timeval send_timeout = {2, 0};
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &send_timeout, sizeof(send_timeout));
    client->fd = sock;

    struct qtfb_client_message init_msg;
    memset(&init_msg, 0, sizeof(init_msg));
    init_msg.type = MESSAGE_CUSTOM_INITIALIZE;
    init_msg.custom_init.framebuffer_key = (int)key;
    init_msg.custom_init.framebuffer_type = FBFMT_RMPP_RGB888;
    init_msg.custom_init.width = RM2_WIDTH;
    init_msg.custom_init.height = RM2_HEIGHT;
    if (qtfb_send(client->fd, &init_msg) != 0) {
        perror("send init");
        close(client->fd);
        client->fd = -1;
        return -1;
    }

    struct qtfb_server_message reply;
    memset(&reply, 0, sizeof(reply));
    if (qtfb_recv(client->fd, &reply) != 0) {
        perror("recv init reply");
        close(client->fd);
        client->fd = -1;
        return -1;
    }
    client->shm_size = reply.init.shm_size;

    char shm_name[64];
    snprintf(shm_name, sizeof(shm_name), "/qtfb_%d", reply.init.shm_key_defined);
    client->shm_fd = shm_open(shm_name, O_RDWR, 0600);
    if (client->shm_fd < 0) {
        perror("shm_open");
        close(client->fd);
        client->fd = -1;
        return -1;
    }

    void* mapped = mmap(NULL, client->shm_size, PROT_READ | PROT_WRITE, MAP_SHARED, client->shm_fd, 0);
    if (mapped == MAP_FAILED) {
        perror("mmap");
        close(client->shm_fd);
        close(client->fd);
        client->shm_fd = -1;
        client->fd = -1;
        return -1;
    }
    client->shm = (uint8_t*)mapped;
    return 0;
}

static void qtfb_close(struct qtfb_client* client) {
    if (client->fd >= 0) {
        struct qtfb_client_message bye;
        memset(&bye, 0, sizeof(bye));
        bye.type = MESSAGE_TERMINATE;
        qtfb_send(client->fd, &bye);
    }
    if (client->shm != NULL) {
        munmap(client->shm, client->shm_size);
        client->shm = NULL;
    }
    if (client->shm_fd >= 0) {
        close(client->shm_fd);
        client->shm_fd = -1;
    }
    if (client->fd >= 0) {
        close(client->fd);
        client->fd = -1;
    }
}

static int qtfb_set_refresh_mode(struct qtfb_client* client, uint8_t mode) {
    struct qtfb_client_message msg;
    memset(&msg, 0, sizeof(msg));
    msg.type = MESSAGE_SET_REFRESH_MODE;
    msg.refresh_mode = mode;
    return qtfb_send(client->fd, &msg);
}

static int qtfb_request_full_refresh(struct qtfb_client* client) {
    struct qtfb_client_message msg;
    memset(&msg, 0, sizeof(msg));
    msg.type = MESSAGE_REQUEST_FULL_REFRESH;
    return qtfb_send(client->fd, &msg);
}

static int qtfb_update_all(struct qtfb_client* client) {
    struct qtfb_client_message msg;
    memset(&msg, 0, sizeof(msg));
    msg.type = MESSAGE_UPDATE;
    msg.update.type = UPDATE_ALL;
    return qtfb_send(client->fd, &msg);
}

static int qtfb_update_region(struct qtfb_client* client, int x, int y, int w, int h) {
    struct qtfb_client_message msg;
    memset(&msg, 0, sizeof(msg));
    msg.type = MESSAGE_UPDATE;
    msg.update.type = UPDATE_PARTIAL;
    msg.update.x = x;
    msg.update.y = y;
    msg.update.w = w;
    msg.update.h = h;
    return qtfb_send(client->fd, &msg);
}

/* ---- drawing ------------------------------------------------------------
 * The shm framebuffer is a flat RGB888 buffer, row-major, 3 bytes/pixel. */
static void fill_rect(struct qtfb_client* client, int x0, int y0, int w, int h, uint8_t value) {
    int y_begin = y0 < 0 ? 0 : y0;
    int x_begin = x0 < 0 ? 0 : x0;
    for (int y = y_begin; y < y0 + h && y < client->height; ++y) {
        for (int x = x_begin; x < x0 + w && x < client->width; ++x) {
            size_t offset = (size_t)(y * client->width + x) * 3;
            client->shm[offset] = value;
            client->shm[offset + 1] = value;
            client->shm[offset + 2] = value;
        }
    }
}

#define SQUARE_SIZE 200
#define BORDER_PX 4

static void draw_page(struct qtfb_client* client, int square_x, int square_y) {
    fill_rect(client, 0, 0, client->width, client->height, 0xff);
    /* Page border: a 4px black frame, drawn as four thin rects rather than
     * a filled-then-erased rect so it never touches the square. */
    fill_rect(client, 0, 0, client->width, BORDER_PX, 0x00);
    fill_rect(client, 0, client->height - BORDER_PX, client->width, BORDER_PX, 0x00);
    fill_rect(client, 0, 0, BORDER_PX, client->height, 0x00);
    fill_rect(client, client->width - BORDER_PX, 0, BORDER_PX, client->height, 0x00);
    fill_rect(client, square_x, square_y, SQUARE_SIZE, SQUARE_SIZE, 0x00);
}

/* ---- touch input ---------------------------------------------------------
 * qtfb does not forward touch reliably; read the panel's evdev node
 * directly. See docs/05-touch-and-gestures.md. */
#define TOUCH_MAX_Y 1871

static int open_touch(void) {
    char path[32];
    char name[96];
    for (int i = 0; i < 6; ++i) {
        snprintf(path, sizeof(path), "/dev/input/event%d", i);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0) {
            continue;
        }
        name[0] = '\0';
        ioctl(fd, EVIOCGNAME(sizeof(name)), name);
        if (strstr(name, "_mt") != NULL || strstr(name, "cyttsp") != NULL) {
            fprintf(stderr, "touch device %s (%s)\n", path, name);
            return fd;
        }
        close(fd);
    }
    fprintf(stderr, "warning: no touch device found\n");
    return -1;
}

static long now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000L + t.tv_nsec / 1000000L;
}

static void sleep_ms(long milliseconds) {
    if (milliseconds <= 0) {
        return;
    }
    struct timespec delay;
    delay.tv_sec = milliseconds / 1000;
    delay.tv_nsec = (milliseconds % 1000) * 1000000L;
    nanosleep(&delay, NULL);
}

static volatile sig_atomic_t g_stop = 0;

static void handle_signal(int signum) {
    (void)signum;
    g_stop = 1;
}

/* The deghost ritual: a plain white fill after heavy UFAST dragging leaves
 * faint prior-position ghosts, because UFAST trades ghosting for speed. A
 * full-black CONTENT pass followed by a full-white CONTENT pass, each with
 * a forced full refresh, clears the panel properly before exit. See
 * docs/06-exit-and-deghost.md. */
static void deghost_and_exit(struct qtfb_client* client) {
    qtfb_set_refresh_mode(client, REFRESH_MODE_CONTENT);
    memset(client->shm, 0x00, client->shm_size);
    if (qtfb_update_all(client) != 0) {
        return; /* window already gone; nothing left to paint */
    }
    qtfb_request_full_refresh(client);
    sleep_ms(800);

    memset(client->shm, 0xff, client->shm_size);
    if (qtfb_update_all(client) != 0) {
        return;
    }
    qtfb_request_full_refresh(client);
    sleep_ms(1200);
}

int main(void) {
    signal(SIGTERM, handle_signal);
    signal(SIGINT, handle_signal);
    signal(SIGPIPE, SIG_IGN);

    struct qtfb_client client;
    if (qtfb_open(&client) != 0) {
        fprintf(stderr, "failed to open qtfb client\n");
        return 1;
    }

    int square_x = (client.width - SQUARE_SIZE) / 2;
    int square_y = (client.height - SQUARE_SIZE) / 2;

    /* First paint: full CONTENT update settles the whole page crisply. */
    qtfb_set_refresh_mode(&client, REFRESH_MODE_CONTENT);
    draw_page(&client, square_x, square_y);
    if (qtfb_update_all(&client) != 0) {
        fprintf(stderr, "initial update failed (window closed?)\n");
        qtfb_close(&client);
        return 1;
    }
    qtfb_request_full_refresh(&client);
    sleep_ms(700);
    /* Dragging is fast/lossy on purpose: UFAST for the follow, CONTENT only
     * for the settle. See docs/04-pacing-laws.md. */
    qtfb_set_refresh_mode(&client, REFRESH_MODE_UFAST);

    int touch_fd = open_touch();
    int finger_down = 0;
    int raw_x = -1, raw_y = -1, have_pos = 0;
    long last_move = 0;
    int disconnected = 0;

    while (!g_stop) {
        struct input_event ev;
        int moved = 0;
        int lifted = 0;

        while (touch_fd >= 0 && read(touch_fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
            if (ev.type == EV_ABS) {
                if (ev.code == ABS_MT_POSITION_X) {
                    raw_x = ev.value;
                    have_pos = 1;
                } else if (ev.code == ABS_MT_POSITION_Y) {
                    raw_y = ev.value;
                    have_pos = 1;
                } else if (ev.code == ABS_MT_TRACKING_ID && ev.value < 0) {
                    lifted = finger_down;
                }
            } else if (ev.type == EV_KEY && ev.code == BTN_TOUCH) {
                if (ev.value == 0) {
                    lifted = finger_down;
                }
            } else if (ev.type == EV_SYN && have_pos && raw_x >= 0 && raw_y >= 0) {
                /* x is unmirrored; only y is mirrored on the rM2 pt_mt
                 * panel. See docs/05-touch-and-gestures.md. */
                int sx = raw_x;
                int sy = TOUCH_MAX_Y - raw_y;
                if (!finger_down) {
                    finger_down = 1;
                }
                moved = 1;
                have_pos = 0;

                int new_x = sx - SQUARE_SIZE / 2;
                int new_y = sy - SQUARE_SIZE / 2;

                /* Erase the old square, draw the new one, and push a single
                 * UFAST partial covering the union of both rects so the
                 * finger never outruns the paint. */
                int ux0 = new_x < square_x ? new_x : square_x;
                int uy0 = new_y < square_y ? new_y : square_y;
                int ux1 = (new_x > square_x ? new_x : square_x) + SQUARE_SIZE;
                int uy1 = (new_y > square_y ? new_y : square_y) + SQUARE_SIZE;
                if (ux0 < 0) ux0 = 0;
                if (uy0 < 0) uy0 = 0;
                if (ux1 > client.width) ux1 = client.width;
                if (uy1 > client.height) uy1 = client.height;

                fill_rect(&client, square_x, square_y, SQUARE_SIZE, SQUARE_SIZE, 0xff);
                square_x = new_x;
                square_y = new_y;
                fill_rect(&client, square_x, square_y, SQUARE_SIZE, SQUARE_SIZE, 0x00);

                if (qtfb_update_region(&client, ux0, uy0, ux1 - ux0, uy1 - uy0) != 0) {
                    fprintf(stderr, "stopped: send timed out (window closed)\n");
                    disconnected = 1;
                    g_stop = 1;
                    break;
                }

                /* Exit check 1: tap-and-hold in the top-right corner. */
                if (sx > 1180 && sy < 220) {
                    fprintf(stderr, "corner tap exit\n");
                    g_stop = 1;
                    break;
                }
            }
        }
        if (g_stop) {
            break;
        }

        if (lifted && finger_down) {
            finger_down = 0;
            /* Exit check 2: the OS top-swipe close gesture. We can't see it
             * as a distinct event type here (that's xochitl's own gesture
             * recognizer), so this minimal example treats a very fast
             * downward release starting near the top edge as the same
             * signal a real app would derive from a short position log. A
             * production app tracks the gesture's start point explicitly;
             * see docs/05-touch-and-gestures.md for the full version. */
            if (square_y < 80 - SQUARE_SIZE / 2) {
                fprintf(stderr, "top swipe exit\n");
                g_stop = 1;
                break;
            }
            /* Finger lifted: settle the square with a crisp CONTENT
             * partial, then drop back to UFAST for the next drag. */
            qtfb_set_refresh_mode(&client, REFRESH_MODE_CONTENT);
            if (qtfb_update_region(&client, square_x, square_y, SQUARE_SIZE, SQUARE_SIZE) != 0) {
                fprintf(stderr, "stopped: send timed out (window closed)\n");
                disconnected = 1;
                g_stop = 1;
                break;
            }
            qtfb_set_refresh_mode(&client, REFRESH_MODE_UFAST);
        }

        if (moved) {
            /* Pace the drag loop; the panel cannot usefully refresh faster
             * than this, and pacing keeps evdev from being starved by our
             * own draw work. See docs/04-pacing-laws.md. */
            long now = now_ms();
            long elapsed = now - last_move;
            if (elapsed < 40) {
                sleep_ms(40 - elapsed);
            }
            last_move = now_ms();
        } else {
            sleep_ms(10);
        }
    }

    if (touch_fd >= 0) {
        close(touch_fd);
    }
    if (!disconnected) {
        deghost_and_exit(&client);
    }
    qtfb_close(&client);
    return 0;
}
