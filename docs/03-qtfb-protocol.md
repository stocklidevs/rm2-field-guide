# Chapter 3: The qtfb Protocol

Chapter 2 introduced qtfb as "a socket plus shared memory" exposed by the
xovi extension of the same name, and noted that it's what an AppLoad app
with `"qtfb": true` actually gets handed. This chapter is the protocol
itself: how to connect, negotiate a framebuffer, write pixels, request
updates, and — the part every first attempt gets wrong — how to detect that
the user has closed your window.

Treat everything here as "how the protocol works as observed against a
current install," not a frozen spec. qtfb is community-maintained homebrew;
field-verify struct layouts against the actual `qtfb-client.h`/`common.h`
headers shipped with whatever version you install (see chapter 2's install
pointer), and keep your build script printing something you can diff against
a new version after any update.

## The socket

qtfb listens on a Unix domain socket at:

```
/tmp/qtfb.sock
```

using `SOCK_SEQPACKET` (not `SOCK_STREAM`). This matters: SEQPACKET
preserves message boundaries the way a datagram socket does, but over a
reliable, connection-oriented transport — so each `send()` you make arrives
as exactly one `recv()` on the other end, with no need for you to frame or
length-prefix your own messages. Every message this chapter describes is a
single fixed-size struct sent as one packet.

Connecting is standard `AF_UNIX` client code:

```c
int sock = socket(AF_UNIX, SOCK_SEQPACKET, 0);
struct sockaddr_un addr = { .sun_family = AF_UNIX };
strncpy(addr.sun_path, "/tmp/qtfb.sock", sizeof(addr.sun_path) - 1);
connect(sock, (struct sockaddr*)&addr, sizeof(addr));
```

## Identifying yourself: `QTFB_KEY`

qtfb needs to know which AppLoad-launched process is on the other end of a
given socket connection, so it can hand back the correct shared-memory
segment. AppLoad sets an environment variable, **`QTFB_KEY`**, in your
process's environment before exec'ing it (this is why your manifest's
`environment` field exists — AppLoad populates `QTFB_KEY` alongside whatever
you add there). Read it and parse it as an integer; that integer is your
**framebuffer key**, and it's what you send back to qtfb in the
initialize message below:

```c
const char* key_str = getenv("QTFB_KEY");
unsigned int framebuffer_key = (unsigned int)strtoul(key_str, NULL, 10);
```

If `QTFB_KEY` is unset or fails to parse, you were not launched by AppLoad
in a qtfb-enabled context — fail loudly rather than guessing a key.

## Initializing: `MESSAGE_CUSTOM_INITIALIZE`

Send a custom-initialize message (type `2`) carrying your framebuffer key,
the pixel format you want, and the surface dimensions:

```c
struct qtfb_client_message msg = {0};
msg.type = MESSAGE_CUSTOM_INITIALIZE;           /* 2 */
msg.custom_init.framebuffer_key  = framebuffer_key;
msg.custom_init.framebuffer_type = FBFMT_RMPP_RGB888; /* 1 */
msg.custom_init.width  = 1404;
msg.custom_init.height = 1872;
send(sock, &msg, sizeof(msg), 0);
```

`FBFMT_RMPP_RGB888` is the format you want for the rM2's panel: 3 bytes per
pixel, row-major, no padding assumed beyond what `width` implies. (Other
format constants exist in the headers — `FBFMT_RM2FB`, `FBFMT_RMPP_RGBA8888`,
`FBFMT_RMPP_RGB565` — but RGB888 at 1404×1872 is the one that matches a
stock rM2's panel geometry and is the one this guide uses throughout.)

qtfb replies with an init response carrying two fields you need to complete
setup:

```c
struct qtfb_server_message reply;
recv(sock, &reply, sizeof(reply), 0);
size_t shm_size       = reply.init.shm_size;
int    shm_key_defined = reply.init.shm_key_defined;
```

## Mapping the shared memory

`shm_key_defined` is used to build the POSIX shared-memory object name qtfb
created for you:

```c
char shm_name[64];
snprintf(shm_name, sizeof(shm_name), "/qtfb_%d", shm_key_defined);

int shm_fd = shm_open(shm_name, O_RDWR, 0600);
void* pixels = mmap(NULL, shm_size, PROT_READ | PROT_WRITE, MAP_SHARED, shm_fd, 0);
```

`pixels` is now your framebuffer. Layout is exactly what you asked for at
init time: RGB888, row-major, 1404 pixels wide, each pixel 3 bytes
(`r, g, b`). The panel itself is grayscale — there is no color subpixel
hardware to speak of — so **set `r == g == b`** for every pixel; the value
you choose is the gray level, 0 = black through 255 = white (verify polarity
against your install; some qtfb-shim configurations invert this, and it is
cheap to check visually before writing a whole rendering pipeline against
the wrong assumption).

Byte offset for pixel `(x, y)`:

```c
size_t offset = (size_t)(y * width + x) * 3;
pixels[offset + 0] = gray;  /* r */
pixels[offset + 1] = gray;  /* g */
pixels[offset + 2] = gray;  /* b */
```

## Pushing updates to the panel

Writing into the mmap'd shared memory changes what's in the buffer, but it
does not, by itself, make anything happen on the panel — you still have to
tell qtfb (which forwards the request into xochitl's waveform-computing TCON
thread from chapter 1) to actually push a region. That's `MESSAGE_UPDATE`
(type `1`), with a sub-type distinguishing a full-surface push from a
rectangular partial one.

Full-surface update:

```c
struct qtfb_client_message msg = {0};
msg.type = MESSAGE_UPDATE;      /* 1 */
msg.update.type = UPDATE_ALL;   /* 0 */
send(sock, &msg, sizeof(msg), 0);
```

Partial (rectangular) update — cheaper and usually what you want for
anything beyond an initial full paint:

```c
struct qtfb_client_message msg = {0};
msg.type = MESSAGE_UPDATE;        /* 1 */
msg.update.type = UPDATE_PARTIAL; /* 1 */
msg.update.x = x;
msg.update.y = y;
msg.update.w = w;
msg.update.h = h;
send(sock, &msg, sizeof(msg), 0);
```

Only pixels you've already written into shared memory *and* covered by an
update rect (or a full update) will be pushed — writing to the mmap without
sending an update message is invisible to the user, and sending an update
for a rect you never wrote fresh data into just re-pushes whatever was
already there.

## Choosing waveform quality: `MESSAGE_SET_REFRESH_MODE`

Not every update needs (or wants) the same waveform. A fast-moving sprite
benefits from a cheap, ghosty mode that updates in a couple of frames; a
final settled page of text wants the slow, clean mode. `MESSAGE_SET_REFRESH_MODE`
(type `5`) selects which waveform class subsequent `MESSAGE_UPDATE` calls use,
until you change it again:

```c
struct qtfb_client_message msg = {0};
msg.type = MESSAGE_SET_REFRESH_MODE; /* 5 */
msg.refresh_mode = REFRESH_MODE_CONTENT; /* see table below */
send(sock, &msg, sizeof(msg), 0);
```

| Constant                | Value | Use for |
|--------------------------|-------|---------|
| `REFRESH_MODE_UFAST`     | 0     | Fastest, roughest — high-fps motion, moving sprites, scrubbing. Expect visible ghosting. |
| `REFRESH_MODE_FAST`      | 1     | Faster than content-quality, cleaner than UFAST — a middle ground for motion that still needs some legibility. |
| `REFRESH_MODE_ANIMATE`   | 2     | Tuned specifically for sustained animation sequences. |
| `REFRESH_MODE_CONTENT`   | 3     | Good general-purpose quality for text/content redraws that aren't full-page. |
| `REFRESH_MODE_UI`        | 4     | Highest quality, slowest — final, settled screens where ghosting must be minimal. |

A common pattern this guide's reference apps use: run a moving element in
`UFAST` for smoothness, then periodically issue a `CONTENT`-mode partial
update over the same region to wipe the accumulated ghost trail — "fast,
then settle."

## Forcing a deep clean: `MESSAGE_REQUEST_FULL_REFRESH`

Ghosting accumulates over many partial updates even in good modes; the
panel's "true black" and "true white" drift toward gray over time. Type
`6` requests a full deep refresh (the flashing black/white cycle you've
likely seen e-readers do) that resets that accumulated error:

```c
struct qtfb_client_message msg = {0};
msg.type = MESSAGE_REQUEST_FULL_REFRESH; /* 6 */
send(sock, &msg, sizeof(msg), 0);
```

Don't call this on every frame — it's visually disruptive and defeats the
point of partial updates — but do call it periodically (e.g., on
page/screen transitions, or every N seconds during a long animation) so
ghosting doesn't accumulate indefinitely.

## Touch input: use evdev, not `MESSAGE_USERINPUT`

The protocol does define an input message, `MESSAGE_USERINPUT` (type `4`),
carrying `input_type`, `dev_id`, `x`, `y`, `d` fields for touch events routed
back to your client. In practice this path is unreliable — inconsistent
delivery, missing events, coordinate quirks depending on version — and this
guide does not recommend building on it. **Read the touchscreen's evdev
device directly instead**; chapter 5 covers this in full (device node
discovery, event parsing, coordinate mapping to the 1404×1872 surface). If
you do poll for `MESSAGE_USERINPUT` anyway (e.g. as a secondary signal),
treat it as best-effort, never as your only touch path.

## The critical trick: detecting a closed window

Chapter 2 explained the lifecycle fact this section operationalizes: the
compositor does not tell you when the user closes your window. It just
stops reading from your end of the socket. Concretely, that means:

1. Your `send()` calls stop being drained by anything, so once the kernel's
   socket send buffer fills, the **next `send()` blocks** — potentially
   forever, since qtfb-side compositor teardown may never resume reading.
2. Separately, an actual clean disconnect (socket closed, EOF) can also
   happen and shows up as `recv()` returning `0`.

The fix for (1) is a send timeout, set once right after `connect()`:

```c
struct timeval send_timeout = { .tv_sec = 2, .tv_usec = 0 };
setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, &send_timeout, sizeof(send_timeout));
```

With `SO_SNDTIMEO` set, a `send()` into a socket nobody is reading returns
`-1` with `errno == EAGAIN`/`EWOULDBLOCK` after ~2 seconds instead of hanging
your process indefinitely. **This is the only reliable "the window closed"
signal you get** — treat a timed-out send as your cue to clean up and exit,
not as a transient error worth retrying.

Pair it with a non-blocking poll of the receive side, so you catch a clean
disconnect even between update sends:

```c
struct qtfb_server_message probe;
ssize_t got = recv(sock, &probe, sizeof(probe), MSG_DONTWAIT);
if (got == 0) {
    /* server closed the connection */
} else if (got < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
    /* nothing pending, still alive */
} else if (got > 0) {
    /* a real server message arrived (e.g. MESSAGE_USERINPUT) */
}
```

Run this poll on every frame tick (or at least every send), alongside the
send-timeout check, and you'll reliably detect window closure regardless of
which teardown path the compositor took.

## Message layout sketch

The wire format is a fixed-size tagged struct: a type byte/int followed by a
union of payloads, sized to the largest member. This is a sketch to build a
mental model from — **verify exact field types, ordering, and padding
against the qtfb headers of your installed version** before relying on it,
since struct layout is exactly the kind of thing a protocol update can
change:

```c
/* Client -> server */
struct qtfb_client_message {
    uint8_t type;   /* MESSAGE_* */
    union {
        struct { int framebuffer_key; uint8_t framebuffer_type; }              init;         /* type 0 */
        struct { int x, y, w, h; int type; /* UPDATE_ALL/UPDATE_PARTIAL */ }   update;       /* type 1 */
        struct { int framebuffer_key; uint8_t framebuffer_type;
                  uint16_t width, height; }                                    custom_init;  /* type 2 */
        int refresh_mode;                                                                   /* type 5 */
        /* type 3 (TERMINATE) and type 6 (REQUEST_FULL_REFRESH) carry no payload */
    };
};

/* Server -> client */
struct qtfb_server_message {
    uint8_t type;
    union {
        struct { int shm_key_defined; size_t shm_size; } init;        /* reply to type 2 */
        struct { int input_type, dev_id, x, y, d; }       user_input; /* MESSAGE_USERINPUT, type 4 */
    };
};
```

Message type constants:

```c
#define MESSAGE_INITIALIZE          0
#define MESSAGE_UPDATE               1
#define MESSAGE_CUSTOM_INITIALIZE    2
#define MESSAGE_TERMINATE            3
#define MESSAGE_USERINPUT            4
#define MESSAGE_SET_REFRESH_MODE     5
#define MESSAGE_REQUEST_FULL_REFRESH 6
```

`MESSAGE_TERMINATE` (type `3`) is worth sending yourself on a clean exit —
it's a courtesy signal telling qtfb you're releasing this framebuffer key
deliberately, rather than qtfb having to notice your process died.

## Traps

- **Trusting `/tmp/qtfb.sock` framing like a stream socket.** It's
  `SOCK_SEQPACKET`; you get exactly one message per `recv()` matching one
  `send()` on the other end. Don't add your own length-prefixing — it's
  redundant and will desync you against the real protocol.
- **Forgetting `r == g == b`.** The panel is grayscale; sending arbitrary
  RGB tuples doesn't error, it just produces confusing gray output that
  doesn't match what you intended, or silently only reads one channel
  depending on the shim in front of it.
- **Writing pixels without sending an update.** The mmap write and the
  "push it to the panel" request are two separate steps. A very common bug
  is rendering correctly into shared memory and then wondering why nothing
  changed on screen — because no `MESSAGE_UPDATE` was ever sent for that
  region.
- **Full-refreshing every frame.** It's visually jarring and slow; reserve
  `MESSAGE_REQUEST_FULL_REFRESH` for periodic ghost-cleanup, not routine
  updates.
- **Building input handling on `MESSAGE_USERINPUT`.** It exists but is not
  reliable enough to depend on. Read evdev directly (chapter 5).
- **Skipping `SO_SNDTIMEO`.** Without it, closing your app's window from the
  device UI can leave your process blocked forever inside `send()`, invisible
  to both the user and to `systemctl`/process listings as "stuck," not
  "exited." This is the single most common way a first qtfb app becomes an
  unkillable zombie during development.
- **Hardcoding struct layout from this chapter into production code without
  cross-checking headers.** This sketch is for building intuition; the
  actual field types/ordering live in the qtfb headers shipped with your
  installed extension version, and a protocol update can change them.
