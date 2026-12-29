/* SPDX-License-Identifier: MIT */
/* Opens the capture card itself (no OBS needed) at the size of a 1080p or 720p, 2D or 3D input and watches it for five
 * minutes: every gap in the frames, with the card's own counters at that moment (MS2130). It changes nothing
 * on the card. Writes card-test-<input>.txt and one picture. */
#define COBJMACROS
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <stdarg.h>
#define main ctl_main
#include "open_ms2130_ctl.c"
#undef main

static FILE *logf_;
static void say(const char *f, ...) {
    va_list a;
    va_start(a, f); vprintf(f, a); va_end(a); fflush(stdout);
    if (logf_) { va_start(a, f); vfprintf(logf_, f, a); va_end(a); fflush(logf_); }
}

/* --- card registers --- */
#define WIN(n) (0xF62Eu + (n) * 12u)     /* x0 x1, then y0 y1 twice */
static int xr(unsigned a, uint8_t *v) {
    uint8_t c[8] = { 0xB5, (uint8_t)(a >> 8), (uint8_t)a }, r[8];
    int e = hid_xfer(c, r, 1000);
    if (e) return e;
    if (r[0] != 0xB5) return -1;
    *v = r[3];
    return 0;
}
static int xw(unsigned a, uint8_t v) {
    uint8_t c[8] = { OP_WRITE_XDATA, (uint8_t)(a >> 8), (uint8_t)a, v }, r[8];
    return hid_xfer(c, r, 1000);
}
static int r16(unsigned a, unsigned *v) {
    uint8_t l, h;
    if (xr(a, &l) || xr(a + 1u, &h)) return -1;
    *v = l | (unsigned)h << 8;
    return 0;
}
static int w16(unsigned a, unsigned v) { return xw(a, (uint8_t)v) || xw(a + 1u, (uint8_t)(v >> 8)); }
static int set_lines(int n, unsigned y0, unsigned y1, unsigned y2, unsigned y3) {
    return w16(WIN(n) + 4u, y0) || w16(WIN(n) + 6u, y1) || w16(WIN(n) + 8u, y2) || w16(WIN(n) + 10u, y3);
}
static int latch(void) { return xw(0xF620u, 1u); }

static void dump(const char *when) {
    uint8_t d[6];
    say("card %s:", when);
    for (uint8_t p = 0; p <= 18; p++) {
        if (read_page(p, d) != 0) { say(" %u:-", p); continue; }
        say(" %u:%02x%02x%02x%02x%02x%02x", p, d[0], d[1], d[2], d[3], d[4], d[5]);
    }
    say("\n");
}

/* --- capture --- */
static IMFSourceReader *reader;
static unsigned W, H;                    /* of the stream */
static unsigned PW, PH;
static IMFMediaSource *source;
static uint8_t *frame;                   /* the newest whole one, YUY2 */
static CRITICAL_SECTION cs;
static volatile LONG frames, small_, gaps, quit, ended;
static volatile HRESULT last_hr;
static volatile DWORD last_flags;
static LONGLONG first_t, last_t, step;
static HANDLE pump_h;
#define STREAM ((DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM)

/* What the pump notes: gaps in the card's times, late arrivals and frames identical to the one before */
typedef struct { LONG frame; double lost, at; } gap_t;
#define GAPS 512u
static gap_t gap[GAPS];
static volatile LONG same_, late_;
static double worst_ms;
static LARGE_INTEGER qf, q0, q_last;
static double since(const LARGE_INTEGER *a, const LARGE_INTEGER *b) { return (double)(b->QuadPart - a->QuadPart) * 1000.0 / (double)qf.QuadPart; }
static uint32_t sum(const uint8_t *y) {
    uint32_t h = 2166136261u;
    for (unsigned k = 0; k < W * H * 2u; k += 254u) h = (h ^ y[k]) * 16777619u;
    return h;
}

static DWORD WINAPI pump(void *arg) {
    uint32_t last_sum = 0;
    (void)arg;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    while (!quit) {
        IMFSample *s = NULL;
        IMFMediaBuffer *b = NULL;
        DWORD fl = 0, idx, len = 0;
        LONGLONG t = 0;
        BYTE *p;
        HRESULT hr = IMFSourceReader_ReadSample(reader, STREAM, 0, &idx, &fl, &t, &s);
        if (FAILED(hr) || (fl & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM))) {
            last_hr = hr; last_flags = fl; ended = 1;
            if (s) IMFSample_Release(s);
            return 0;
        }
        if (!s) continue;
        if (SUCCEEDED(IMFSample_ConvertToContiguousBuffer(s, &b)) && SUCCEEDED(IMFMediaBuffer_Lock(b, &p, NULL, &len))) {
            EnterCriticalSection(&cs);
            if (len == W * H * 2u) {
                memcpy(frame, p, len);
                { uint32_t h = sum(p); if (frames && h == last_sum) same_++; last_sum = h; }
            }
            else { if (!small_) say("  a frame of %lu bytes instead of %u\n", len, W * H * 2u); small_++; }
            LARGE_INTEGER q;
            QueryPerformanceCounter(&q);
            if (!frames) first_t = t;
            else {
                double ms = since(&q_last, &q);
                if (ms > (double)step / 10000.0 * 1.5) late_++;
                if (ms > worst_ms) worst_ms = ms;
                if (t - last_t > step + step / 2) {
                    if (gaps < (LONG)GAPS) gap[gaps] = (gap_t){ frames, (double)(t - last_t) / (double)step - 1.0, since(&q0, &q) / 1000.0 };
                    gaps++;
                }
            }
            q_last = q;
            last_t = t;
            frames++;
            LeaveCriticalSection(&cs);
            IMFMediaBuffer_Unlock(b);
        }
        if (b) IMFMediaBuffer_Release(b);
        IMFSample_Release(s);
    }
    return 0;
}

static IMFMediaSource *open_card(void) {
    IMFAttributes *a = NULL;
    IMFActivate **v = NULL;
    IMFMediaSource *src = NULL;
    UINT32 n = 0;
    MFCreateAttributes(&a, 1);
    IMFAttributes_SetGUID(a, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    HRESULT hr = MFEnumDeviceSources(a, &v, &n);
    if (FAILED(hr)) say("  listing cameras failed: 0x%08lx\n", hr);
    for (UINT32 i = 0; i < n; i++) {
        WCHAR *link = NULL;
        UINT32 len;
        if (!src && SUCCEEDED(IMFActivate_GetAllocatedString(v[i], &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &link, &len))) {
            CharLowerW(link);
            if (wcsstr(link, L"vid_345f") || wcsstr(link, L"vid_534d")) {
                hr = IMFActivate_ActivateObject(v[i], &IID_IMFMediaSource, (void **)&src);
                if (FAILED(hr)) say("  opening the card failed: 0x%08lx\n", hr);
            }
            CoTaskMemFree(link);
        }
        IMFActivate_Release(v[i]);
    }
    CoTaskMemFree(v);
    IMFAttributes_Release(a);
    return src;
}

/* 1 = the stream was opened */
static int start(unsigned w, unsigned h1, unsigned h2) {
    IMFMediaSource *src = open_card();
    IMFMediaType *t = NULL;
    HRESULT hr;
    int found = 0;
    if (!src) { say("  the card's video could not be opened (is another program using it?)\n"); return 0; }
    hr = MFCreateSourceReaderFromMediaSource(src, NULL, &reader);
    if (FAILED(hr)) { say("  source reader: 0x%08lx\n", hr); IMFMediaSource_Shutdown(src); IMFMediaSource_Release(src); return 0; }
    source = src;
    for (DWORD i = 0; !found && SUCCEEDED(IMFSourceReader_GetNativeMediaType(reader, STREAM, i, &t)); i++) {
        GUID g;
        UINT64 size = 0, rate = 0;
        IMFMediaType_GetGUID(t, &MF_MT_SUBTYPE, &g);
        IMFMediaType_GetUINT64(t, &MF_MT_FRAME_SIZE, &size);
        IMFMediaType_GetUINT64(t, &MF_MT_FRAME_RATE, &rate);
        W = (unsigned)(size >> 32); H = (unsigned)size;
        unsigned num = (unsigned)(rate >> 32), den = (unsigned)rate;
        if (IsEqualGUID(&g, &MFVideoFormat_YUY2) && W == w && (H == h1 || H == h2) && den && num / den >= 23) {
            say("  opening %ux%u YUY2, %.2f fps\n", W, H, (double)num / den);
            step = 10000000LL * den / num;
            hr = IMFSourceReader_SetCurrentMediaType(reader, STREAM, NULL, t);
            if (FAILED(hr)) say("  choosing it failed: 0x%08lx\n", hr);
            else found = 1;
            IMFMediaType_Release(t);
            if (!found) break;
        } else IMFMediaType_Release(t);
    }
    if (!found) { say("  no working %ux%u YUY2 at 23 fps or more\n", w, h1); IMFSourceReader_Release(reader); reader = NULL; IMFMediaSource_Shutdown(source); IMFMediaSource_Release(source); return 0; }
    PW = W; PH = H;
    frame = calloc(W * H, 2);
    if (!frame) return 0;
    frames = small_ = gaps = ended = same_ = late_ = 0; worst_ms = 0; QueryPerformanceFrequency(&qf); QueryPerformanceCounter(&q0);
    quit = 0;
    pump_h = CreateThread(NULL, 0, pump, NULL, 0, NULL);
    return 1;
}
static int stop(void) {
    quit = 1;
    if (WaitForSingleObject(pump_h, 2000) != WAIT_OBJECT_0) {
        IMFMediaSource_Shutdown(source);        /* no frames: this ends the wait for one */
        if (WaitForSingleObject(pump_h, 5000) != WAIT_OBJECT_0) { say("  the reader is stuck\n"); return 0; }
    }
    CloseHandle(pump_h);
    IMFSourceReader_Release(reader);
    reader = NULL;
    IMFMediaSource_Shutdown(source);
    IMFMediaSource_Release(source);
    free(frame);
    Sleep(1000);
    return 1;
}

static LONG watch_for(const char *what, unsigned ms) {
    LONG f0 = frames, g0 = gaps, s0 = small_;
    LONGLONG t0 = last_t;
    Sleep(ms);
    LONG n = frames - f0;
    say("  %s: %ld frames in %.1f s", what, n, ms / 1000.0);
    if (n > 1 && last_t > t0 && f0) say(" (%.3f fps by the card's times)", n * 1e7 / (double)(last_t - t0));
    say(", %ld gaps, %ld of the wrong size\n", gaps - g0, small_ - s0);
    if (ended) say("  THE STREAM ENDED: 0x%08lx, flags %lx\n", last_hr, last_flags);
    return n;
}

static uint8_t *grab(void) {
    uint8_t *c = malloc(W * H * 2u);
    if (!c) return NULL;
    EnterCriticalSection(&cs);
    memcpy(c, frame, W * H * 2u);
    LeaveCriticalSection(&cs);
    return c;
}

static uint8_t clip(int v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }
/* Every k-th column and line; the widths that come out are multiples of 4 */
static void save_bmp(const char *name, const uint8_t *y, unsigned k) {
    unsigned w = PW / k, h = PH / k;
    uint32_t bytes = w * h * 3u;
    BITMAPFILEHEADER f = { 0x4D42, 54u + bytes, 0, 0, 54u };
    BITMAPINFOHEADER i = { 40, (LONG)w, -(LONG)h, 1, 24, BI_RGB, bytes, 0, 0, 0, 0 };
    uint8_t *o = malloc(bytes), *q = o;
    FILE *fp = o ? fopen(name, "wb") : NULL;
    if (!fp) { say("  could not write %s\n", name); free(o); return; }
    for (unsigned r = 0; r < h; r++) for (unsigned x = 0; x < w; x++) {
        const uint8_t *l = y + r * k * PW * 2u, *p = l + (x * k & ~1u) * 2u;
        int c = 298 * (l[x * k * 2u] - 16), u = p[1] - 128, v = p[3] - 128;
        *q++ = clip((c + 516 * u + 128) >> 8);
        *q++ = clip((c - 100 * u - 208 * v + 128) >> 8);
        *q++ = clip((c + 409 * v + 128) >> 8);
    }
    fwrite(&f, sizeof f, 1, fp); fwrite(&i, sizeof i, 1, fp); fwrite(o, bytes, 1, fp);
    fclose(fp); free(o);
    say("  saved %s\n", name);
}

/* Mean difference between lines a.. of y and lines b.. */
static double rows(const uint8_t *y, unsigned a, unsigned b, unsigned n) {
    double s = 0;
    for (unsigned r = 0; r < n; r++) for (unsigned x = 0; x < PW; x += 4) s += abs(y[((a + r) * PW + x) * 2u] - y[((b + r) * PW + x) * 2u]);
    return s / (n * (PW / 4.0));
}
/* Brightest minus darkest pixel of lines a to b - 1 */
static int range(const uint8_t *y, unsigned a, unsigned b) {
    int lo = 255, hi = 0;
    for (unsigned r = a; r < b; r++) for (unsigned x = 8; x < PW - 8; x++) {
        int v = y[(r * PW + x) * 2u];
        if (v < lo) lo = v;
        if (v > hi) hi = v;
    }
    return hi - lo;
}

/* Status page 19: jumps, doubts, input and output VSYNCs, USB frames, late */
static uint8_t c0[6];
static unsigned long ct[6];
static int counters(int first) {
    uint8_t d[6];
    if (read_page(19, d)) return -1;
    for (int i = 0; i < 6; i++) { if (!first) ct[i] += (uint8_t)(d[i] - c0[i]); else ct[i] = 0; c0[i] = d[i]; }
    return 0;
}
/* A picture made of two film frames has a line where they meet. Counts the lines that differ from the one above far more
 * than their neighbours do, in one picture a second */
static unsigned short torn[2206];
static unsigned looked;
static void look_for_seams(void) {
    static double d[2206];
    uint8_t *p = grab();
    if (!p) return;
    looked++;
    for (unsigned y = 1; y < 2205; y++) d[y] = rows(p, y, y - 1, 1);
    for (unsigned y = 4; y < 2202; y++) {
        if (y > 1076 && y < 1130) continue;
        double n = (d[y - 3] + d[y - 2] + d[y + 2] + d[y + 3]) / 4;
        if (d[y] > 3 && d[y] > 2.5 * n) torn[y]++;
    }
    free(p);
}
static void watch(unsigned seconds) {
    LONG f0, g0, g, s0, l0, w0;
    LONGLONG t0;
    int have = !is_s_pid(dev_pid);
    if (have && counters(1)) have = 0;
    EnterCriticalSection(&cs);
    f0 = frames; g0 = g = gaps; s0 = same_; l0 = late_; w0 = small_; t0 = last_t; worst_ms = 0;
    LeaveCriticalSection(&cs);
    memset(torn, 0, sizeof torn); looked = 0;
    for (unsigned t = 0; t < seconds * 10u && !ended; t++) {
        Sleep(100);
        if (PH == 2206u && t % 10u == 9u) look_for_seams();
        if (have && t % 20u == 19u && gaps == g) counters(0);       /* the counters wrap after 4 s at 60 fps */
        for (; g < gaps; g++) {
            if (have) counters(0);
            if (g - g0 >= 40) continue;
            if (g < (LONG)GAPS) say("  gap at %.1f s: %.1f frames missing", gap[g].at, gap[g].lost);
            if (have) say("; so far %ld frames in Windows, card: %lu USB frames, %lu outputs, %lu inputs, %lu jumps, %lu doubts, %lu late",
                frames - f0, ct[4], ct[3], ct[2], ct[0], ct[1], ct[5]);
            say("\n");
        }
        if (t % 300u == 299u) { printf("  %u s, %ld gaps\n", (t + 1u) / 10u, gaps - g0); fflush(stdout); }
    }
    if (have) counters(0);
    EnterCriticalSection(&cs);
    LONG n = frames - f0;
    say("  %ld frames in %u s, %.3f fps by the card's times, %ld gaps, %ld of the wrong size\n", n, seconds,
        last_t > t0 ? n * 1e7 / (double)(last_t - t0) : 0.0, gaps - g0, small_ - w0);
    say("  %ld arrived late in the PC, the longest wait was %.1f ms; %ld were identical to the one before\n", late_ - l0, worst_ms, same_ - s0);
    LeaveCriticalSection(&cs);
    if (looked) {
        say("  lines that stand out in %u pictures (line x times):", looked);
        for (unsigned y = 0; y < 2205; y++) if (torn[y]) say(" %ux%u", y, torn[y]);
        say("\n");
    }
    if (have) say("  card: %lu USB frames, %lu outputs, %lu inputs, %lu jumps, %lu doubts, %lu late\n", ct[4], ct[3], ct[2], ct[0], ct[1], ct[5]);
    if (ended) say("  THE STREAM ENDED: 0x%08lx, flags %lx\n", last_hr, last_flags);
}

static unsigned in_w, in_h;
static void test(unsigned w, unsigned h) {
    char name[64];
    for (int i = 1; i <= 3; i++) {
        say("Stream, try %d\n", i);
        if (start(w, h, h + (h & 1u))) {
            LONG n = watch_for("first 5 s", 5000);
            dump("while streaming");
            if (n && !ended) {
                uint8_t *p = grab();
                if (p) {
                    snprintf(name, sizeof name, "card-test-%ux%u%s.bmp", in_w, in_h, is_s_pid(dev_pid) ? "-s" : "");
                    save_bmp(name, p, 1);
                    if (h == 2205u) say("  lines 2048 to 2203 against lines 0 to 155: difference %.2f (0 = the card repeats them)\n", rows(p, 2048, 0, 156));
                    free(p);
                }
                say("Five minutes. Leave the film or game running and the PC alone.\n");
                watch(300);
                dump("at the end");
                stop();
                return;
            }
            if (!ended) { say("  no frames came\n"); stop(); return; }
            stop();
        }
        Sleep(1000);
    }
}

int main(void) {
    uint8_t d[6];
    unsigned w, h;
    InitializeCriticalSection(&cs);
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    HRESULT hr = MFStartup(MF_VERSION, MFSTARTUP_NOSOCKET);
    if (FAILED(hr)) say("Media Foundation: 0x%08lx\n", hr);
    if (hid_init() < 0 || open_device(NULL, -1, 0, 0) < 0) say("No single open-ms213x card found\n");
    else if (read_page(0, d) != 0) say("The card does not run open-ms213x\n");
    else {
        char name[64];
        in_w = w = d[1] | d[2] << 8; in_h = h = d[3] | d[4] << 8;
        snprintf(name, sizeof name, "card-test-%ux%u%s.txt", w, h, is_s_pid(dev_pid) ? "-s" : "");
        logf_ = fopen(name, "w");
        say("product %04x, input %ux%u, flags %02x\n", dev_pid, w, h, d[0]);
        dump("before");
        if (!(d[0] & 1u)) say("No HDMI signal\n");
        else if ((w == 1920 && (h == 2205 || h == 1080)) || (w == 1280 && h == 1470)) test(w, h);
        else if (w == 1280 && h == 720) test(1920, 1080);      /* enlarged by the card, as 3DConsoleBridge asks for it */
        else say("Send 1080p or 720p, 2D or 3D, and run this again\n");
    }
    say("Done.\n");
    if (logf_) fclose(logf_);
    printf("The results are in the card-test files next to this program. Press Enter to close.\n");
    getchar();
    ExitProcess(0);                      /* also when the reader is stuck in Media Foundation */
}
