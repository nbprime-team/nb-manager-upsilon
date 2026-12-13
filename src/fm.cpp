/*
 * fm.cpp -- native (Upsilon external app) rewrite of the HP Prime FileManager.hpappdir.
 *
 * This is a port of the Python file manager (FileManager.hpappdir/fm.py) to C++ on top of
 * the G1 SDK (Project Muteki syscalls + besta_fixes).  Layout, colours, key bindings and
 * behaviour follow the Python original.  All text is drawn from embedded GNU Unifont
 * bitmaps (8x16 ASCII, 16x16 CJK) plus a GB2312 table, straight into the LCD framebuffer
 * when the firmware exposes it.
 *
 * Build:  make            -> fm.elf + fmen.elf (external apps, linked at 0x30900000)
 *         make firmware   -> armfir.elf built at 0x30600000
 *
 * Keys (HP Prime physical keycodes as reported by Besta's ui_event primitive -- see KMAP_*
 * below and the -DFM_KEYMAP_GETKEY switch if a different table is needed).
 */
#include <stdint.h>
#include <string.h>
#include <stdlib.h>

#include "muteki.h"
#include "besta_fixes.h"

extern "C" {
/* Declared by the SDK but missing from libsyscalls.a's header set. */
extern int _wfcopy(const UTF16 *src, const UTF16 *dst);
/* Backlight control, used by the SDK's own hello/event samples only as declarations. */
extern void LCDOff(void);
extern void LCDOn(void);
/* Flush a file opened with __wfopen (declared in muteki/file.h, repeated here so the host
 * shim does not need the whole header). */
extern int __fflush(file_descriptor_t *stream);
/* SetSystemVariable(85, 2, 1) -- SYSVAR_SYSPWCTRL / SET / TRUE -- is called by every SDK
 * sample to keep the app in the foreground; no header declares it. */
extern unsigned long SetSystemVariable(unsigned short type, unsigned short mode, unsigned long value);
}

/* ============================================================================
 * 0. Syscall stubs that the SDK headers do not declare
 * ============================================================================ */
/* see src/wfcopy.s: _wfcopy 0x10276 */


/* Tiny UTF-8 -> UTF-16 helper for the logger (the full converter lives in section 3).
 * `slot` selects one of three static buffers. */

static UTF16 *utf16_of_static(const char *s, int slot) {
    static UTF16 bufs[2][64];
    UTF16 *out = bufs[slot ? 1 : 0];
    int o = 0;
    if (!s) s = "";
    for (int i = 0; s[i] && o < 62; ++i) out[o++] = (UTF16)(unsigned char)s[i];
    out[o] = 0;
    return out;
}

/* ============================================================================
 * 0b. File log
 *
 * The app reboots before anything can be read off the screen on some firmware builds, so
 * every startup stage is appended to a log file instead:  C:\APPS\fm.log
 * (with fm.log and A:\APPS\fm.log as fallbacks).  Both use only SDK file calls:
 * __wfopen / _fwrite / _fclose.  Only the first ~700 bytes are kept and no log call may
 * itself be able to fault (every descriptor is checked before it is used).
 * ============================================================================ */
#ifdef FM_NO_LOG
#define LOG(msg)
#else
#define LOG(msg) log_line(msg)
#endif

static file_descriptor_t *g_log_fd = 0;
static int g_log_state = 0; /* 0 = untried, 1 = open, -1 = failed */

/* On-device probe result: __wfopen("C:\\APPS\\fm.log", "wb") works, append mode does not, and
 * a second writable open in the same session fails.  So the file is opened ONCE and the
 * handle is kept open for the whole session; every line is written immediately (plus a
 * best-effort flush) so the card holds the trace even if the firmware reboots underneath. */
static void log_line(const char *msg) {
    static char buf[1024];
    static int used = 0;
    if (g_log_state == 0) {
        g_log_state = -1;
        _wmkdir(utf16_of_static("C:\\APPS", 1));
        g_log_fd = __wfopen(utf16_of_static("C:\\APPS\\fm.log", 0),
                            utf16_of_static("wb", 1));
        if (!g_log_fd)
            g_log_fd = __wfopen(utf16_of_static("C:\\fm.log", 0), utf16_of_static("wb", 1));
        if (g_log_fd) g_log_state = 1;
    }
    if (g_log_state != 1 || !g_log_fd) return;
    int n = 0;
    for (; msg[n] && used < (int)sizeof(buf) - 1; ++n) buf[used++] = msg[n];
    if (n) {
        _fwrite(buf, 1, (size_t)used, g_log_fd);
        __fflush(g_log_fd);
        used = 0;
    }
}

/* ============================================================================
 * 1. Keycodes
 *
 * fm.py polls hpprime.keyboard() whose bit numbers are PPL GETKEY codes, while a native app
 * receives Besta's raw scancode (prime_keydown = ptr[8] >> 16).  See the KEYMAP table below:
 * both numbering schemes are accepted at the same time, so the app cannot end up bound to
 * the wrong table.  Letter keys report the lowercase ASCII value of the letter in both
 * schemes, which is what the shortcuts and the text input use.
 * ============================================================================ */
/* Authoritative HP Prime G1 device keycodes, verified against the hardware scan matrix
 * (primetcc/rt/hp_input.h).  The PPL GETKEY numbering the Python original used is a
 * DIFFERENT table and mixing the two is the documented trap: the right arrow's device code
 * 0x04 equals GETKEY's esc, and the left arrow's 0x02 equals GETKEY's up.  So navigation
 * only ever matches the device codes below -- unambiguous by construction. */
#define DK_ESC 0x01
#define DK_LEFT 0x02
#define DK_UP 0x03
#define DK_RIGHT 0x04
#define DK_DOWN 0x05
#define DK_BACKSPACE 0x0C
#define DK_ENTER 0x0D
#define DK_SPACE 0x20
#define DK_ON 0x83
#define DK_F1 0x91 /* symb */
#define DK_F2 0xB2 /* plot */
#define DK_F3 0xB3 /* num  */
#define DK_F4 0xB4 /* view */
#define DK_F5 0xB5 /* cas  */
#define DK_F6 0x93 /* menu */
#define DK_HELP 0x95 /* help key (also 'h') */

/* Letter shortcuts match the ASCII code of the letter only.  Guessing the alpha-layer
 * device code is what made 'y' and 's' both trigger rename: the keypad reports the KEY
 * number (7/Q=0x51, 8=0x52, 9=0x53, ...), so several letters can land on codes that other
 * code paths also use.  Navigation and every critical action work from the device-keycode
 * table above, and confirmations accept enter/esc, so nothing depends on the letters. */
static inline bool k_is_letter(unsigned k, char lower) {
    return k == (unsigned)(unsigned char)lower || k == (unsigned)(unsigned char)(lower - 32);
}

static inline bool k_is_up(unsigned k) { return k == DK_UP; }
static inline bool k_is_down(unsigned k) { return k == DK_DOWN; }
static inline bool k_is_enter(unsigned k) { return k == DK_ENTER; }
static inline bool k_is_esc(unsigned k) { return k == DK_ESC; }
static inline bool k_is_left(unsigned k) { return k == DK_LEFT; }
static inline bool k_is_right(unsigned k) { return k == DK_RIGHT; }
static inline bool k_is_bs(unsigned k) { return k == DK_BACKSPACE; }


/* Letter/navigation aliases: same physical keys in both tables, reported as the lowercase
 * ASCII code of the letter (a=14 ... y=42, space=49). */
/* text input range */
#define KL_FIRST_PRINT 0x20
#define KL_LAST_PRINT 0x7E

/* Printable ASCII range accepted by the text input dialog. */
#define KL_FIRST_PRINT 0x20
#define KL_LAST_PRINT 0x7E

/* ============================================================================
 * 2. Geometry / colours
 * ============================================================================ */
#define SCREEN_W 320
#define SCREEN_H 240

/* UI font: GNU Unifont, embedded as a compact subset (build/font-uf/font_uf.h).
 *
 * 163 glyphs: ASCII 8x16 (Unifont ships a half-width ASCII face) plus the interface's
 * CJK/graphic glyphs at 16x16.  Total ink data is under 4 KB, so -- unlike the 900 KB blob
 * that was unstable on this device -- the tables are small static data in the image.
 * Text is drawn from embedded bitmaps (direct framebuffer or FillRect); no firmware
 * font/text API is called.
 */
#ifdef FM_LANG_EN
#include "ui_en.h"
#else
#include "ui_zh.h"
#endif

#include "font_uf.h"
#include "font_gb.h" /* GB2312: 7445 glyphs + the byte pair -> Unicode map */

#define TEXT_CELL_H (UF_CELL_H + 1) /* 16 px glyph box + 1 px leading */
#define HALF_ADV 8                  /* 8x16 ASCII advance */
#define FULL_ADV 16                 /* 16x16 CJK/graphic advance */
#define CJK_ADV FULL_ADV
#define SIZE_COL_W (7 * HALF_ADV) /* widest human_size() output is "1023.9M" */

/* 24-bit RGB palette.  These are variables rather than constants so the header menu can
 * switch between the light (black/white/light-blue) and night palettes at runtime. */
static int g_col_bg = 0xFFFFFF;
static int g_col_head = 0xDBEAFE;
static int g_col_head_tx = 0x111827;
static int g_col_sel = 0xBFDBFE;
static int g_col_sel_tx = 0x111827;
static int g_col_tx = 0x111827;
static int g_col_dir = 0x1D4ED8;
static int g_col_sz = 0x6B7280;
static int g_col_footbg = 0xEFF6FF;
static int g_col_dlgb = 0x93C5FD;
static int g_col_dlg = 0xFFFFFF;
static int g_col_head_idle = 0xF3F4F6;
static int g_col_sel_idle = 0xE0F2FE;
static int g_col_divider = 0xE5E7EB;
static int g_col_folder = 0x60A5FA;
static int g_col_folder_tab = 0x3B82F6;
static int g_col_file_edge = 0x9CA3AF;
static int g_col_scroll = 0x93C5FD;
static int g_col_scroll_thumb = 0x2563EB;

static bool g_night = false;

static void apply_theme(bool night) {
    g_night = night;
    if (night) {
        g_col_bg = 0x0B1220;
        g_col_head = 0x1E3A8A;
        g_col_head_tx = 0xF8FAFC;
        g_col_sel = 0x1E40AF;
        g_col_sel_tx = 0xF8FAFC;
        g_col_tx = 0xE5E7EB;
        g_col_dir = 0x93C5FD;
        g_col_sz = 0x9CA3AF;
        g_col_footbg = 0x111827;
        g_col_dlgb = 0x60A5FA;
        g_col_dlg = 0x1F2937;
        g_col_head_idle = 0x111827;
        g_col_sel_idle = 0x1E293B;
        g_col_divider = 0x374151;
        g_col_folder = 0x60A5FA;
        g_col_folder_tab = 0x3B82F6;
        g_col_file_edge = 0x9CA3AF;
        g_col_scroll = 0x334155;
        g_col_scroll_thumb = 0x60A5FA;
    } else {
        g_col_bg = 0xFFFFFF;
        g_col_head = 0xDBEAFE;
        g_col_head_tx = 0x111827;
        g_col_sel = 0xBFDBFE;
        g_col_sel_tx = 0x111827;
        g_col_tx = 0x111827;
        g_col_dir = 0x1D4ED8;
        g_col_sz = 0x6B7280;
        g_col_footbg = 0xEFF6FF;
        g_col_dlgb = 0x93C5FD;
        g_col_dlg = 0xFFFFFF;
        g_col_head_idle = 0xF3F4F6;
        g_col_sel_idle = 0xE0F2FE;
        g_col_divider = 0xE5E7EB;
        g_col_folder = 0x60A5FA;
        g_col_folder_tab = 0x3B82F6;
        g_col_file_edge = 0x9CA3AF;
        g_col_scroll = 0x93C5FD;
        g_col_scroll_thumb = 0x2563EB;
    }
}

#define COL_BG g_col_bg
#define COL_HEAD g_col_head
#define COL_HEAD_TX g_col_head_tx
#define COL_SEL g_col_sel
#define COL_SEL_TX g_col_sel_tx
#define COL_TX g_col_tx
#define COL_DIR g_col_dir
#define COL_SZ g_col_sz
#define COL_FOOTBG g_col_footbg
#define COL_DLGB g_col_dlgb
#define COL_DLG g_col_dlg
#define COL_HEAD_IDLE g_col_head_idle
#define COL_SEL_IDLE g_col_sel_idle
#define COL_DIVIDER g_col_divider
#define COL_FOLDER g_col_folder
#define COL_FOLDER_TAB g_col_folder_tab
#define COL_FILE_EDGE g_col_file_edge
#define COL_SCROLL g_col_scroll
#define COL_SCROLL_THUMB g_col_scroll_thumb

/* Viewer window.  A text file up to VIEW_BUF_MAX bytes is loaded whole, so the scrollbar
 * spans the complete file; larger files are shown one window at a time (scrolling past an
 * edge loads the neighbouring window).  The buffer is parsed in place: vlines[] stores
 * byte ranges into it, so a long line costs no extra memory and horizontal scrolling can
 * reach every character without wrapping. */
#define VIEW_BUF_MAX (64 * 1024)
#define VIEW_HEX_CHUNK 4096
#define VIEW_LINE_CAP 4096
/* Viewer line pitch: one 16 px glyph row plus 2 px so descenders and the next line never
 * touch (10 px was too tight and made the text look overlapped). */
#define VIEW_LINE_H 18
/* Width of the draggable scrollbar at the right edge of the viewer. */
#define VIEW_SCROLL_W 9
#define VIEW_SCROLL_MIN 20

/* GB2312 (and the GBK subset that shares its layout) decoding: a lead byte 0xA1..0xF7
 * followed by a trail byte 0xA1..0xFE maps through gb2312_map.  Chinese source files on the
 * calculator are usually stored this way, not as UTF-8. */
static unsigned int gb2312_decode(const unsigned char *p, int *used) {
    unsigned char hi = p[0];
    if (hi < 0xA1 || hi > 0xF7 || !p[1]) {
        *used = 1;
        return 0xFFFD;
    }
    unsigned char lo = p[1];
    if (lo < 0xA1 || lo > 0xFE) {
        *used = 1;
        return 0xFFFD;
    }
    *used = 2;
    unsigned int cp = gb2312_map[(hi - 0xA1) * 94 + (lo - 0xA1)];
    return cp;
}

/* Is this byte string valid UTF-8?  If not, the viewer decodes it as GB2312. */
static bool is_utf8(const unsigned char *s, int n) {
    int i = 0;
    while (i < n) {
        unsigned char c = s[i];
        int extra;
        if (c < 0x80) {
            ++i;
            continue;
        } else if ((c & 0xE0) == 0xC0) {
            extra = 1;
        } else if ((c & 0xF0) == 0xE0) {
            extra = 2;
        } else if ((c & 0xF8) == 0xF0) {
            extra = 3;
        } else {
            return false;
        }
        if (i + extra >= n) return true; /* truncated tail: acceptable */
        for (int k = 1; k <= extra; ++k)
            if ((s[i + k] & 0xC0) != 0x80) return false;
        i += extra + 1;
    }
    return true;
}

/* ============================================================================
 * 2b. Boot trace / halt
 *
 * The header shows the startup step while the app starts, so if a syscall misbehaves on a
 * particular firmware the last visible number says where it stopped.  Build with
 * -UFM_BOOT_TRACE to drop the console trace and -UFM_KEY_DEBUG to drop the key readout.
 * ============================================================================ */
static volatile int g_step = 0;
static volatile unsigned g_last_key = 0;

/* A form feed first: printf without \f can crash after the calculator has been switched
 * off and on once (documented Besta OS quirk). */
#ifdef FM_BOOT_TRACE
#define BOOT_SAY(msg) Printf("\f" msg)
#else
#define BOOT_SAY(msg)
#endif

static void boot_step(int n) { g_step = n; }


/* ============================================================================
 * 3. Small helpers
 * ============================================================================ */
static int slen(const char *s) {
    int n = 0;
    if (!s) return 0;
    while (s[n]) ++n;
    return n;
}

static void scpy(char *dst, const char *src, int cap) {
    int i = 0;
    if (cap <= 0) return;
    if (src) {
        for (; src[i] && i < cap - 1; ++i) dst[i] = src[i];
    }
    dst[i] = 0;
}

static void scat(char *dst, const char *src, int cap) {
    int n = slen(dst);
    scpy(dst + n, src, cap - n);
}

static char upper(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }

static char lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

/* UTF-8 -> UTF-16LE conversion, in place into a caller supplied buffer.
 * Returns the number of UTF-16 code units written (excluding the terminator). */
static int utf16_of(const char *s, UTF16 *out, int cap_units) {
    int o = 0;
    if (!s) {
        if (cap_units > 0) out[0] = 0;
        return 0;
    }
    for (int i = 0; s[i] && o < cap_units - 1;) {
        unsigned char c = (unsigned char)s[i];
        unsigned int cp;
        int extra;
        if (c < 0x80) {
            cp = c;
            extra = 0;
        } else if ((c & 0xE0) == 0xC0) {
            cp = c & 0x1F;
            extra = 1;
        } else if ((c & 0xF0) == 0xE0) {
            cp = c & 0x0F;
            extra = 2;
        } else if ((c & 0xF8) == 0xF0) {
            cp = c & 0x07;
            extra = 3;
        } else {
            cp = '?';
            extra = 0;
        }
        i++;
        for (int k = 0; k < extra && s[i]; ++k, ++i)
            cp = (cp << 6) | ((unsigned char)s[i] & 0x3F);
        if (cp > 0xFFFF) cp = '?'; /* no surrogate pairs in this UI */
        out[o++] = (UTF16)cp;
    }
    out[o] = 0;
    return o;
}

/* UTF-16LE -> UTF-8 conversion for long filenames.  The LFN field of find_context_t is
 * UTF-16 (including CJK and surrogate pairs); names are stored as UTF-8 everywhere else in
 * the app, so this is the one place that decodes them. */
static int utf8_of_utf16(const UTF16 *s, char *out, int cap) {
    if (cap <= 0) return 0;
    int o = 0;
    for (int i = 0; s[i] && i < 512; ++i) {
        unsigned int cp = s[i];
        if (cp >= 0xD800 && cp <= 0xDBFF) {
            unsigned int lo = s[i + 1];
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
                ++i;
            } else {
                cp = 0xFFFD;
            }
        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
            cp = 0xFFFD;
        }
        int n = cp < 0x80 ? 1 : cp < 0x800 ? 2 : cp < 0x10000 ? 3 : 4;
        if (o + n >= cap) break;
        if (n == 1) {
            out[o++] = (char)cp;
        } else if (n == 2) {
            out[o++] = (char)(0xC0 | (cp >> 6));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        } else if (n == 3) {
            out[o++] = (char)(0xE0 | (cp >> 12));
            out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        } else {
            out[o++] = (char)(0xF0 | (cp >> 18));
            out[o++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    out[o] = 0;
    return o;
}

/* Decode one UTF-8 sequence; *used receives the byte count consumed. */
static unsigned int utf8_next(const char *s, int *used) {
    unsigned char c = (unsigned char)s[0];
    unsigned int cp;
    int extra;
    if (c < 0x80) {
        *used = 1;
        return c;
    } else if ((c & 0xE0) == 0xC0) {
        cp = c & 0x1F;
        extra = 1;
    } else if ((c & 0xF0) == 0xE0) {
        cp = c & 0x0F;
        extra = 2;
    } else if ((c & 0xF8) == 0xF0) {
        cp = c & 0x07;
        extra = 3;
    } else {
        *used = 1;
        return '?';
    }
    for (int k = 0; k < extra; ++k) {
        if (!s[1 + k]) {
            *used = 1;
            return '?';
        }
        cp = (cp << 6) | ((unsigned char)s[1 + k] & 0x3F);
    }
    *used = extra + 1;
    return cp;
}

/* Human readable size, same formatting rules as the Python version. */
static void human_size(unsigned int n, char *out, int cap) {
    if (n < 1024) {
        char b[24];
        int i = 0;
        unsigned int v = n;
        b[i++] = 'B';
        if (!v) b[i++] = '0';
        while (v) {
            b[i++] = (char)('0' + v % 10);
            v /= 10;
        }
        b[i] = 0;
        for (int j = 0; j < i / 2; ++j) {
            char t = b[j];
            b[j] = b[i - 1 - j];
            b[i - 1 - j] = t;
        }
        scpy(out, b, cap);
        return;
    }
    char num[16];
    unsigned int whole, frac;
    char unit;
    if (n < 1024u * 1024u) {
        whole = n / 1024u;
        frac = ((n % 1024u) * 10u) / 1024u;
        unit = 'K';
    } else {
        whole = n / (1024u * 1024u);
        frac = ((n % (1024u * 1024u)) * 10u) / (1024u * 1024u);
        unit = 'M';
    }
    int i = 0;
    char tmp[12];
    int t = 0;
    if (!whole) tmp[t++] = '0';
    while (whole) {
        tmp[t++] = (char)('0' + whole % 10);
        whole /= 10;
    }
    while (t) num[i++] = tmp[--t];
    num[i++] = '.';
    num[i++] = (char)('0' + frac);
    num[i++] = unit;
    num[i] = 0;
    scpy(out, num, cap);
}

static void u2hex(unsigned int v, int digits, char *out) {
    const char *h = "0123456789ABCDEF";
    for (int i = digits - 1; i >= 0; --i) {
        out[i] = h[v & 0xF];
        v >>= 4;
    }
}

static void u2dec(unsigned int v, char *out) {
    char tmp[12];
    int t = 0, i = 0;
    if (!v) tmp[t++] = '0';
    while (v) {
        tmp[t++] = (char)('0' + v % 10);
        v /= 10;
    }
    while (t) out[i++] = tmp[--t];
    out[i] = 0;
}

/* Log one filesystem syscall result (op, return value, path). */
static void log_fs(const char *op, int r, const char *path) {
#ifdef FM_KEY_DEBUG
    char m[80];
    scpy(m, "  fs ", sizeof(m));
    scat(m, op, sizeof(m));
    scat(m, " r=", sizeof(m));
    char num[16];
    u2dec((unsigned)(r < 0 ? (unsigned)(-r) : (unsigned)r), num);
    if (r < 0) scat(m, "-", sizeof(m));
    scat(m, num, sizeof(m));
    scat(m, " ", sizeof(m));
    scat(m, path, sizeof(m));
    scat(m, "\n", sizeof(m));
    LOG(m);
#else
    (void)op;
    (void)r;
    (void)path;
#endif
}


/* ============================================================================
 * 4. Filesystem layer (port of HPFileSystem in fm.py)
 * ============================================================================ */
#define MAX_NAME 128
#define MAX_PATH 200
#define MAX_ENTRIES 192

struct Entry {
    char name[MAX_NAME];
    unsigned int size;
    unsigned int mtime;
    unsigned char attr;
    bool is_dir;
};

class Fs {
public:
    Entry items[MAX_ENTRIES];
    int count;
    char cwd[MAX_PATH];

    Fs() {
        count = 0;
        cwd[0] = 0;
    }

    /* ---- path helpers ---- */
    static void join(const char *dir, const char *name, char *out, int cap) {
        int n = slen(dir);
        if (n && (dir[n - 1] == '\\' || dir[n - 1] == '/')) {
            scpy(out, dir, cap);
        } else {
            scpy(out, dir, cap);
            scat(out, "\\", cap);
        }
        scat(out, name, cap);
    }

    void path_of(const char *name, char *out, int cap) const { join(cwd, name, out, cap); }

    /* Resolve ".." / "." inside an absolute path, keeping a trailing pattern if any. */
    static void normalize(const char *in, char *out, int cap) {
        char tmp[MAX_PATH];
        int ti = 0;
        tmp[0] = 0;
        /* keep the drive part verbatim */
        int i = 0;
        if (in[1] == ':') {
            tmp[ti++] = in[0];
            tmp[ti++] = ':';
            i = 2;
            if (in[2] == '\\' || in[2] == '/') {
                tmp[ti++] = '\\';
                i = 3;
            }
        } else if (in[0] == '\\') {
            tmp[ti++] = '\\';
            i = 1;
        }
        /* The root separator must exist before the first segment is appended, otherwise
         * "C:" + "SUBDIR" comes out as "C:SUBDIR" and every _wchdir() fails: this was why
         * the arrow keys could not enter or leave a directory. */
        if (ti && tmp[ti - 1] != '\\') {
            if (!(ti == 2 && tmp[1] == ':')) tmp[ti++] = '\\';
            else tmp[ti++] = '\\';
        }
        for (; in[i] && ti < MAX_PATH - 2;) {
            while (in[i] == '\\' || in[i] == '/') ++i;
            if (!in[i]) break;
            char seg[64];
            int si = 0;
            while (in[i] && in[i] != '\\' && in[i] != '/' && si < 63) seg[si++] = in[i++];
            seg[si] = 0;
            if (!strcmp(seg, ".")) continue;
            if (!strcmp(seg, "..")) {
                /* pop one segment */
                int j = ti;
                while (j > 0 && tmp[j - 1] != '\\') --j;
                if (j > 0) ti = j - 1;
                else ti = 0;
                if (ti == 0) {
                    tmp[ti++] = '\\';
                }
                continue;
            }
            if (ti && tmp[ti - 1] != '\\') tmp[ti++] = '\\';
            for (int k = 0; seg[k] && ti < MAX_PATH - 2; ++k) tmp[ti++] = seg[k];
        }
        tmp[ti] = 0;
        if (!ti) {
            scpy(out, "\\", cap);
            return;
        }
        /* "C:" alone is not a usable path: keep the root separator */
        if (ti == 2 && tmp[1] == ':') {
            tmp[ti++] = '\\';
            tmp[ti] = 0;
        }
        scpy(out, tmp, cap);
    }

    /* UTF-16 scratch used for the syscalls; single-threaded UI so one buffer is enough. */
    UTF16 *uw(const char *s) {
        utf16_of(s, utf16_buf, 300);
        return utf16_buf;
    }

    /* Pick a usable starting directory by probing candidate roots with the directory
     * listing syscall.  The firmware's own cwd (see _wgetcurdir) is deliberately not used:
     * it never followed our _wchdir() and it corrupted the caller's buffer. */
    void get_cwd() {
        static const char *candidates[] = { "C:\\", "A:\\", "D:\\" };
        for (int i = 0; i < 3; ++i) {
            char probe[MAX_PATH];
            join(candidates[i], "*.*", probe, MAX_PATH);
            if (probe_ok(probe)) {
                scpy(cwd, candidates[i], MAX_PATH);
                return;
            }
        }
        scpy(cwd, "C:\\", MAX_PATH);
    }

    /* Does a find pattern match at least one entry?  Uses the 8.3 (ASCII) syscall, which
     * is the variant used by the SDK's own KhiCAS file browser. */
    bool probe_ok(const char *ascii_pattern) {
        find_context_t ctx;
        if (_afindfirst((char *)ascii_pattern, &ctx, 0) != 0) return false;
        _findclose(&ctx);
        return true;
    }

    bool chdir(const char *target) {
        char abs[MAX_PATH];
        resolve(target, abs, MAX_PATH);
        short r = _wchdir((UTF16 *)uw(abs));
#ifdef FM_KEY_DEBUG
        {
            char m[64];
            scpy(m, "  chdir call r=", sizeof(m));
            char num[16];
            u2hex((unsigned)r, 2, num);
            scat(m, num, sizeof(m));
            scat(m, " -> ", sizeof(m));
            scat(m, abs, sizeof(m));
            scat(m, "\n", sizeof(m));
            LOG(m);
        }
#endif
        if (r == 0) {
            scpy(cwd, abs, MAX_PATH);
            return true;
        }
        LOG("  chdir: wide failed, trying 8.3\n");
        /* fall back to the DOS 8.3 form (upper case, no long names) */
        char dos[MAX_PATH];
        int o = 0;
        for (int i = 0; abs[i] && o < MAX_PATH - 1; ++i)
            dos[o++] = (abs[i] >= 'a' && abs[i] <= 'z') ? (char)(abs[i] - 32) : abs[i];
        dos[o] = 0;
        if (_achdir(dos) == 0) {
            scpy(cwd, abs, MAX_PATH);
            return true;
        }
        return false;
    }

    /* Resolve a user supplied path relative to cwd. */
    void resolve(const char *target, char *out, int cap) const {
        char tmp[MAX_PATH];
        if (target[1] == ':') {
            scpy(tmp, target, MAX_PATH);
        } else if (target[0] == '\\' || target[0] == '/') {
            char drive[4] = "C:";
            if (cwd[1] == ':') {
                drive[0] = cwd[0];
            }
            scpy(tmp, drive, MAX_PATH);
            scat(tmp, target, MAX_PATH);
        } else {
            join(cwd, target, tmp, MAX_PATH);
        }
        normalize(tmp, out, cap);
    }

    /* ---- directory listing ---- */
    void clear() { count = 0; }

    int find_entry(const char *name) const {
        for (int i = 0; i < count; ++i)
            if (!strcmp(items[i].name, name)) return i;
        return -1;
    }

    void add_entry(const char *name, unsigned int size, unsigned int mtime, unsigned char attr) {
        if (!name[0]) return;
        if (!strcmp(name, ".") || !strcmp(name, "..")) return;
        if (find_entry(name) >= 0) return;
        if (count >= MAX_ENTRIES) return;
        Entry &e = items[count++];
        scpy(e.name, name, MAX_NAME);
        e.size = size;
        e.mtime = mtime;
        e.attr = attr;
        e.is_dir = (attr & 0x10) != 0;
    }

    void sort_entries() {
        /* directories first, then case-insensitive by name (same key as the Python version) */
        for (int i = 1; i < count; ++i) {
            Entry key = items[i];
            int j = i - 1;
            while (j >= 0) {
                const Entry &a = items[j];
                bool a_before = (a.is_dir == key.is_dir)
                                    ? (strcasecmp(a.name, key.name) <= 0)
                                    : (a.is_dir && !key.is_dir);
                if (a_before) break;
                items[j + 1] = items[j];
                --j;
            }
            items[j + 1] = key;
        }
    }

    static int strcasecmp(const char *a, const char *b) {
        for (;;) {
            char ca = lower(*a), cb = lower(*b);
            if (ca != cb) return (int)(unsigned char)ca - (int)(unsigned char)cb;
            if (!ca) return 0;
            ++a;
            ++b;
        }
    }

    /* One _wfindfirst/_wfindnext pass with an attribute mask. */
    /* Copy the entry name out of the find context.
     *
     * filename_lfn is UTF-16 (see find_context_t in the SDK); decode it to the UTF-8 the
     * rest of the app uses, including CJK and surrogate pairs.  Only fall back to the DOS
     * 8.3 field when the LFN pointer is absent/empty.  The old high-byte heuristic treated
     * every CJK name as a plain char string, so Chinese names fell back to the 8.3 alias
     * (which is where the "_" names and the failing copy/open came from). */
    void entry_name(const find_context_t *ctx, char *out, int cap) {
        out[0] = 0;
        if (ctx->filename_lfn) {
            if (utf8_of_utf16(ctx->filename_lfn, out, cap) > 0) return;
        }
        if (ctx->filename) scpy(out, ctx->filename, cap);
    }

    /* One pass with the ASCII find syscall, attribute mask 0 (match everything). */
    int scan_ascii(const char *pattern) {
        find_context_t ctx;
        char pat[MAX_PATH + 8];
        scpy(pat, pattern, sizeof(pat));
        if (_afindfirst(pat, &ctx, 0) != 0) return 0;
        int added = 0;
        for (;;) {
            char name[MAX_NAME];
            entry_name(&ctx, name, MAX_NAME);
            int before = count;
            if (name[0]) {
                add_entry(name, (unsigned int)ctx.size, ctx.mtime, ctx.attrib);
#ifdef FM_KEY_DEBUG
                {
                    char m[80];
                    scpy(m, "  entry ", sizeof(m));
                    char num[16];
                    u2hex((unsigned)ctx.mtime, 8, num);
                    scat(m, num, sizeof(m));
                    scat(m, " sz=", sizeof(m));
                    u2dec((unsigned)ctx.size, num);
                    scat(m, num, sizeof(m));
                    scat(m, " a=", sizeof(m));
                    u2hex(ctx.attrib, 2, num);
                    scat(m, num, sizeof(m));
                    scat(m, " ", sizeof(m));
                    scat(m, name, sizeof(m));
                    scat(m, "\n", sizeof(m));
                    LOG(m);
                }
#endif
            }
            if (count != before) ++added;
            if (_afindnext(&ctx) != 0) break;
        }
        _findclose(&ctx);
        return added;
    }

    /* Same pass through the LFN (wide) find syscall.  Only used when the ASCII variant
     * reports nothing, so a firmware quirk in one of them cannot hide the directory. */
    int scan_wide(const char *pattern) {
        find_context_t ctx;
        UTF16 pat[MAX_PATH + 8];
        utf16_of(pattern, pat, MAX_PATH + 8);
        if (_wfindfirst(pat, &ctx, 0) != 0) return 0;
        int added = 0;
        for (;;) {
            char name[MAX_NAME];
            entry_name(&ctx, name, MAX_NAME);
            int before = count;
            if (name[0]) {
                add_entry(name, (unsigned int)ctx.size, ctx.mtime, ctx.attrib);
#ifdef FM_KEY_DEBUG
                {
                    char m[80];
                    scpy(m, "  entry ", sizeof(m));
                    char num[16];
                    u2hex((unsigned)ctx.mtime, 8, num);
                    scat(m, num, sizeof(m));
                    scat(m, " sz=", sizeof(m));
                    u2dec((unsigned)ctx.size, num);
                    scat(m, num, sizeof(m));
                    scat(m, " a=", sizeof(m));
                    u2hex(ctx.attrib, 2, num);
                    scat(m, num, sizeof(m));
                    scat(m, " ", sizeof(m));
                    scat(m, name, sizeof(m));
                    scat(m, "\n", sizeof(m));
                    LOG(m);
                }
#endif
            }
            if (count != before) ++added;
            if (_wfindnext(&ctx) != 0) break;
        }
        _findclose(&ctx);
        return added;
    }

    /* Directory listing.  Prefer the wide find syscall: it is the one documented to fill
     * the UTF-16 long filename, which is what makes Chinese names render and resolve.
     * Fall back to the ASCII 8.3 find only when the wide variant finds nothing. */
    void list_dir(const char *path_opt) {
        clear();
        char pattern[MAX_PATH];
        if (path_opt && path_opt[0]) {
            scpy(pattern, path_opt, MAX_PATH);
        } else {
            scpy(pattern, cwd, MAX_PATH);
        }
        int n = slen(pattern);
        if (n && (pattern[n - 1] == '\\' || pattern[n - 1] == '/')) {
            scat(pattern, "*.*", MAX_PATH);
        } else if (n && pattern[n - 1] != '*') {
            scat(pattern, "\\*.*", MAX_PATH);
        }
        scan_wide(pattern);
        if (!count) scan_ascii(pattern);
#ifdef FM_LIST_EXTRA_MASKS
        /* Belt and braces for firmwares that filter on the attribute mask. */
        if (!count) {
            static const int masks[3] = { 0x37, 0xFF, 0x00 };
            for (int i = 0; i < 3 && !count; ++i) {
                find_context_t ctx;
                UTF16 pat[MAX_PATH + 8];
                utf16_of(pattern, pat, MAX_PATH + 8);
                if (_wfindfirst(pat, &ctx, masks[i]) != 0) continue;
                for (;;) {
                    char name[MAX_NAME];
                    entry_name(&ctx, name, MAX_NAME);
                    if (name[0]) {
                add_entry(name, (unsigned int)ctx.size, ctx.mtime, ctx.attrib);
#ifdef FM_KEY_DEBUG
                {
                    char m[80];
                    scpy(m, "  entry ", sizeof(m));
                    char num[16];
                    u2hex((unsigned)ctx.mtime, 8, num);
                    scat(m, num, sizeof(m));
                    scat(m, " sz=", sizeof(m));
                    u2dec((unsigned)ctx.size, num);
                    scat(m, num, sizeof(m));
                    scat(m, " a=", sizeof(m));
                    u2hex(ctx.attrib, 2, num);
                    scat(m, num, sizeof(m));
                    scat(m, " ", sizeof(m));
                    scat(m, name, sizeof(m));
                    scat(m, "\n", sizeof(m));
                    LOG(m);
                }
#endif
            }
                    if (_wfindnext(&ctx) != 0) break;
                }
                _findclose(&ctx);
            }
        }
#endif
        sort_entries();
    }

    int attr_of(const char *full) { return (int)(unsigned short)_wfgetattr((UTF16 *)uw(full)); }

    bool is_dir(const char *full) {
        int a = attr_of(full);
        if (a == 0 || a == -1 || a == 0xFFFF) return false;
        return (a & 0x10) != 0;
    }

    /* DOS 8.3 rendering of a path (upper case), used as a fallback for the wide syscalls:
     * several of the _w* calls only accept names the FAT layer can shorten. */
    static void to_dos(const char *in, char *out, int cap) {
        int o = 0;
        for (int i = 0; in[i] && o < cap - 1; ++i) {
            char c = in[i];
            out[o++] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : c;
        }
        out[o] = 0;
    }

    bool mkdir(const char *full) {
        int r = _wmkdir((UTF16 *)uw(full));
        log_fs("mkdir-w", r, full);
        if (r == 0) return true;
        char dos[MAX_PATH];
        to_dos(full, dos, MAX_PATH);
        r = _amkdir(dos);
        log_fs("mkdir-83", r, dos);
        return r == 0;
    }

    bool remove_file(const char *full) {
        /* the SDK documents 0 == ok for the wide filesystem calls, so accept both 0 and a
         * non-zero "true" here and log the value so the correct one is visible in fm.log */
        bool r = __wremove((UTF16 *)uw(full));
        log_fs("rmfile-w", r ? 0 : -1, full);
        if (r) return true;
        char dos[MAX_PATH];
        to_dos(full, dos, MAX_PATH);
        bool r2 = _aremove(dos);
        log_fs("rmfile-83", r2 ? 0 : -1, dos);
        if (r2) return true;
        char withslash[MAX_PATH];
        scpy(withslash, full, MAX_PATH);
        bool r3 = __wremove((UTF16 *)uw(withslash));
        log_fs("rmfile-ws", r3 ? 0 : -1, withslash);
        return r3;
    }

    /* Removing a directory is the one filesystem call that behaves differently across
     * firmware builds, so every variant is tried and logged: the wide call, the same call
     * with a trailing backslash, the DOS 8.3 call, and finally _aremove (which the Python
     * FileManager effectively used for directories too). */
    bool remove_dir(const char *full) {
        int r = _wrmdir((UTF16 *)uw(full));
        log_fs("rmdir-w", r, full);
        if (r == 0) return true;

        char withslash[MAX_PATH];
        scpy(withslash, full, MAX_PATH);
        int n = slen(withslash);
        if (n + 1 < MAX_PATH && n && withslash[n - 1] != '\\') {
            withslash[n] = '\\';
            withslash[n + 1] = 0;
        }
        r = _wrmdir((UTF16 *)uw(withslash));
        log_fs("rmdir-ws", r, withslash);
        if (r == 0) return true;

        char dos[MAX_PATH];
        to_dos(full, dos, MAX_PATH);
        r = _armdir(dos);
        log_fs("rmdir-83", r, dos);
        if (r == 0) return true;

        bool rb = _aremove(dos);
        log_fs("rmdir-83rm", rb ? 0 : -1, dos);
        return rb;
    }

    bool rename(const char *a, const char *b) {
        UTF16 ua[300], ub[300];
        utf16_of(a, ua, 300);
        utf16_of(b, ub, 300);
        int r = _wrename(ua, ub);
        log_fs("rename-w", r, b);
        if (r == 0) return true;
        char da[MAX_PATH], db[MAX_PATH];
        to_dos(a, da, MAX_PATH);
        to_dos(b, db, MAX_PATH);
        int r2 = _arename(da, db);
        log_fs("rename-83", r2, db);
        return r2 == 0;
    }

    /* Manual copy through the (verified) fopen/read/write calls: some firmware builds
     * refuse _wfcopy for an existing destination or for names it cannot shorten. */
    bool copy_manual(const char *a, const char *b) {
        static unsigned char buf[2048];
        UTF16 um[8];
        utf16_of("rb", um, 8);
        file_descriptor_t *in = __wfopen((UTF16 *)uw(a), um);
        if (!in) {
            log_fs("copy-in-open", -1, a);
            return false;
        }
        UTF16 umw[8];
        utf16_of("wb", umw, 8);
        file_descriptor_t *out = __wfopen((UTF16 *)uw(b), umw);
        if (!out) {
            _fclose(in);
            log_fs("copy-out-open", -1, b);
            return false;
        }
        size_t total = 0;
        for (;;) {
            size_t got = _fread(buf, 1, sizeof(buf), in);
            if (got == 0) break;
            size_t put = _fwrite(buf, 1, got, out);
            if (put != got) {
                log_fs("copy-write", -1, b);
                _fclose(in);
                _fclose(out);
                return false;
            }
            total += got;
        }
        _fclose(in);
        _fclose(out);
        log_fs("copy-manual ok bytes", (int)total, b);
        return true;
    }

    bool copy_file(const char *a, const char *b) {
        UTF16 ua[300], ub[300];
        utf16_of(a, ua, 300);
        utf16_of(b, ub, 300);
        int r = _wfcopy(ua, ub);
        log_fs("wfcopy", r, b);
        if (r == 0) return true;
        log_fs("wfcopy failed, manual", r, a);
        return copy_manual(a, b);
    }

    /* Snapshot buffers for the recursive helpers.  Only the NAME of each entry is needed,
     * and only for the current level, so two sets of 8 levels cost 2*8*192*128 = 384 KB of
     * BSS -- a full Entry array per level would have been 2.2 MB, which is why the depth
     * used to be limited to two levels and deleting a folder with subfolders failed. */
    static char scratch_names[2][8][MAX_ENTRIES][MAX_NAME];
    static unsigned char scratch_flags[2][8][MAX_ENTRIES];

    /* recursive delete (Python: delete/delete_dir) */
    bool remove_recursive(const char *full, int depth) {
        if (depth >= 8) return false; /* scratch is eight levels deep */
        if (!is_dir(full)) return remove_file(full);
        /* snapshot the listing: the recursion below re-uses the shared entry array */
        char (*names)[MAX_NAME] = scratch_names[depth & 1][depth & 7];
        unsigned char *flags = scratch_flags[depth & 1][depth & 7];
        int saved = count;
        list_dir(full);
        int n = count > MAX_ENTRIES ? MAX_ENTRIES : count;
        for (int i = 0; i < n; ++i) {
            scpy(names[i], items[i].name, MAX_NAME);
            flags[i] = items[i].is_dir ? 1 : 0;
        }
        count = saved; /* nothing to restore: `items` is only appended to by list_dir */
        for (int i = 0; i < n; ++i) {
            char child[MAX_PATH];
            join(full, names[i], child, MAX_PATH);
            if (flags[i]) {
                if (!remove_recursive(child, depth + 1)) return false;
            } else if (!remove_file(child)) {
                return false;
            }
        }
        return remove_dir(full);
    }

    /* recursive copy (Python: copy/copy_dir -- W_COPY does not recurse) */
    bool copy_recursive(const char *src, const char *dst, int depth) {
        if (depth >= 8) return false; /* scratch is eight levels deep */
        if (!is_dir(src)) return copy_file(src, dst);
        if (!mkdir(dst) && !is_dir(dst)) return false;
        char (*names)[MAX_NAME] = scratch_names[depth & 1][depth & 7];
        unsigned char *flags = scratch_flags[depth & 1][depth & 7];
        int saved = count;
        list_dir(src);
        int n = count > MAX_ENTRIES ? MAX_ENTRIES : count;
        for (int i = 0; i < n; ++i) {
            scpy(names[i], items[i].name, MAX_NAME);
            flags[i] = items[i].is_dir ? 1 : 0;
        }
        count = saved;
        for (int i = 0; i < n; ++i) {
            char sp[MAX_PATH], dp[MAX_PATH];
            join(src, names[i], sp, MAX_PATH);
            join(dst, names[i], dp, MAX_PATH);
            if (flags[i]) {
                if (!copy_recursive(sp, dp, depth + 1)) return false;
            } else if (!copy_file(sp, dp)) {
                return false;
            }
        }
        return true;
    }

    /* Number of newlines before `limit`, i.e. the 0-based file line that starts there. */
    int count_lines_before(const char *full, unsigned int limit) {
        UTF16 um[8];
        utf16_of("rb", um, 8);
        file_descriptor_t *f = __wfopen((UTF16 *)uw(full), um);
        if (!f) return 0;
        static unsigned char buf[512];
        unsigned int left = limit;
        int lines = 0;
        while (left) {
            unsigned int step = left > sizeof(buf) ? (unsigned int)sizeof(buf) : left;
            size_t got = _fread(buf, 1, step, f);
            if (!got) break;
            for (size_t i = 0; i < got; ++i)
                if (buf[i] == '\n') ++lines;
            if (got < step) break;
            left -= step;
        }
        _fclose(f);
        return lines;
    }

    /* read a chunk of a file (Python: read_file_chunk) */
    int read_chunk(const char *full, unsigned int offset, unsigned int size, unsigned char *buf) {
        UTF16 um[8];
        utf16_of("rb", um, 8);
        file_descriptor_t *f = __wfopen((UTF16 *)uw(full), um);
        if (!f) return 0;
        int got = 0;
        if (__fseek(f, (long)offset, 0) == 0) {
            size_t r = _fread(buf, 1, size, f);
            got = (int)r;
        } else {
            /* some firmwares do not support fseek on this handle: re-open and skip */
            unsigned int left = offset;
            while (left) {
                unsigned int step = left > 512 ? 512 : left;
                size_t r = _fread(buf, 1, step, f);
                if (r != step) {
                    _fclose(f);
                    return 0;
                }
                left -= step;
            }
            size_t r = _fread(buf, 1, size, f);
            got = (int)r;
        }
        _fclose(f);
        return got;
    }

private:
    UTF16 utf16_buf[300];
};

/* Definitions for Fs's static recursion scratch. */
char Fs::scratch_names[2][8][MAX_ENTRIES][MAX_NAME];
unsigned char Fs::scratch_flags[2][8][MAX_ENTRIES];

/* Key auto repeat timing in ms (a plain "up/down" tap still moves exactly one row). */
#define FM_REPEAT_DELAY 400
#define FM_REPEAT_PERIOD 90

/* ============================================================================
 * 5. Input: event thread + polling facade (KeyReader / mouse in fm.py)
 * ============================================================================ */
struct Input {
    volatile unsigned keycode;
    /* Small touch queue: down/move/up are kept in order so a tap that happens while the
     * main loop is busy (or right after a long-press menu opens) is not lost. */
    struct TouchEv {
        unsigned char type; /* 1 = down, 2 = move, 8 = up */
        short x, y;
    };
    volatile TouchEv tq[64];
    volatile int tq_head, tq_tail;

    unsigned prev_key;
    int held;
    /* auto repeat state (see wait_key) */
    unsigned repeat_key;
    int repeat_held_ms;
    int repeat_next_ms;

    Input() {
        keycode = 0;
        tq_head = tq_tail = 0;
        prev_key = 0;
        held = 0;
        repeat_key = 0;
        repeat_held_ms = 0;
        repeat_next_ms = 0;
    }

    void push_touch(int type, int x, int y) {
        /* Coalesce consecutive move events so a slow redraw cannot overflow the queue
         * and lose the following up (which would leave a tap unprocessed). */
        if (type == 2 && tq_head != tq_tail) {
            int prev = (tq_head - 1) & 63;
            if (tq[prev].type == 2) {
                tq[prev].x = (short)x;
                tq[prev].y = (short)y;
                return;
            }
        }
        int next = (tq_head + 1) & 63;
        if (next == tq_tail) tq_tail = (tq_tail + 1) & 63; /* full: drop the oldest */
        tq[tq_head].type = (unsigned char)type;
        tq[tq_head].x = (short)x;
        tq[tq_head].y = (short)y;
        tq_head = next;
    }

    thread_t *thread;

    static int entry(void *self) {
        Input *in = (Input *)self;
        ClearAllEvents();
        ui_event_t e;
        for (;;) {
            if (GetEvent(&e)) {
                unsigned *ptr = (unsigned *)&e;
                unsigned type = ptr[7];
#ifdef FM_KEY_DEBUG
                {
                    char m[40];
                    scpy(m, "ev type=", sizeof(m));
                    char hx[8];
                    u2hex(type, 6, hx);
                    scat(m, hx, sizeof(m));
                    if (type == 0x10) {
                        scat(m, " key=0x", sizeof(m));
                        u2hex(ptr[8] >> 16, 2, hx);
                        scat(m, hx, sizeof(m));
                    }
                    scat(m, "\n", sizeof(m));
                    LOG(m);
                }
#endif
                if (type == 0x10) {
                    in->keycode = ptr[8] >> 16;
                } else if (type == 0x100000) {
                    in->keycode = 0;
                } else if (type == 0x1) { /* touch down */
                    in->push_touch(1, (int)(ptr[8] >> 16), (int)ptr[9]);
                } else if (type == 0x2) { /* touch move */
                    in->push_touch(2, (int)(ptr[8] >> 16), (int)ptr[9]);
                } else if (type == 0x8) { /* touch up */
                    in->push_touch(8, (int)(ptr[8] >> 16), (int)ptr[9]);
                }
            }
        }
        return 0;
    }

    bool threaded;

    /* Start the event thread.  If the firmware refuses to create it the main loop polls
     * GetEvent() itself (see Browser::pump), so a failed thread is not fatal. */
    void start() {
        thread = 0;
        threaded = false;
        prev_key = 0;
        OSSleep(10);
        thread = OSCreateThread(entry, this, 0, 0);
        threaded = (thread != 0);
        LOG(threaded ? "event thread created\n" : "event thread failed, polling\n");
    }

    /* Poll directly (only used when the event thread could not be created). */
    void poll_events() {
        static ui_event_t e;
        if (threaded) return;
        ClearAllEvents();
        if (!GetEvent(&e)) return;
        unsigned *ptr = (unsigned *)&e;
        unsigned type = ptr[7];
        if (type == 0x10 || type == 0x100000)
            keycode = (type == 0x10) ? (ptr[8] >> 16) : 0;
        else if (type == 0x1 || type == 0x2 || type == 0x8) {
            int t = (type == 0x1) ? 1 : (type == 0x2) ? 2 : 8;
            push_touch(t, (int)(ptr[8] >> 16), (int)ptr[9]);
        }
    }

    /* Wait for the next key transition (or timeout).  Returns the keycode or 0. */
    /* Non blocking poll: returns a key when it is newly pressed, or again while it is
     * held (auto repeat after FM_REPEAT_DELAY, then every FM_REPEAT_PERIOD), so holding
     * up/down scrolls continuously instead of moving one row. */
    unsigned wait_key(int timeout_ms) {
        for (int t = 0; t < timeout_ms; t += 4) {
            poll_events();
            unsigned k = keycode;
            if (k) {
                if (k != prev_key) {
                    /* fresh press: act immediately, then wait out the repeat delay */
                    prev_key = k;
                    repeat_key = k;
                    repeat_held_ms = 0;
                    repeat_next_ms = FM_REPEAT_DELAY;
                    return k;
                }
                repeat_held_ms += 4;
                if (repeat_held_ms >= repeat_next_ms) {
                    repeat_next_ms += FM_REPEAT_PERIOD;
                    return k;
                }
            } else {
                prev_key = 0;
                repeat_key = 0;
                repeat_held_ms = 0;
                repeat_next_ms = 0;
            }
            if (tq_head != tq_tail) return 0;
            OSSleep(4);
        }
        return 0;
    }

    /* Wait until every key is released (the firmware only reports transitions, so a
     * modal dialog must not re-trigger on the key that opened it). */
    void wait_release() {
        for (int i = 0; i < 250 && keycode; ++i) OSSleep(4);
        prev_key = 0;
        repeat_key = 0;
        repeat_held_ms = 0;
        repeat_next_ms = 0;
    }

    /* Pop one touch event in order. */
    bool take_touch(int *x, int *y, bool *down, bool *moved, bool *up) {
        if (tq_head == tq_tail) return false;
        unsigned char type = tq[tq_tail].type;
        *x = tq[tq_tail].x;
        *y = tq[tq_tail].y;
        tq_tail = (tq_tail + 1) & 63;
        *down = (type != 8);
        *moved = (type == 2);
        *up = (type == 8);
        return true;
    }

    /* Modal dialogs only need to know that the screen was touched. */
    bool consume_touch() {
        bool any = (tq_head != tq_tail);
        tq_tail = tq_head;
        return any;
    }
};

/* ============================================================================
 * 6. Text rendering: embedded bitmaps, no firmware font calls
 * ============================================================================ */
/* Optional direct framebuffer path.
 *
 * FillRect is a syscall per call, and one screen of 8x16 bitmap text is thousands of tiny
 * FillRect calls -- that is what made dragging the viewer crawl.  The firmware exposes the
 * actual LCD surface through GetActiveLCD(); the G1 samples (doom, Nofrendo) write 32-bit
 * 0xAARRGGBB pixels straight into window1_bufferstart, so the same path lets us draw a
 * whole frame with plain memory writes.  If the surface is unavailable or uses another
 * pixel depth we leave g_fb.ready false and every helper falls back to FillRect. */
struct FbState {
    unsigned int *base;
    int stride;
    bool ready;
};
static FbState g_fb = {0, 0, false};
/* Current ink colour; kept here so the fallback can call rgbSetColor exactly once. */
static int g_color = 0xFFFFFF;

/* Log what GetActiveLCD()/its indirect target actually looks like.  Keeping this in the
 * boot log is what makes a fallback diagnosable on the device: the fields below are the
 * ones the G1 samples (Doom/Nofrendo) read from LCD_MAGIC. */
static void fb_log_candidate(const char *tag, void *surface) {
    char m[192], num[16], hx[12];
    scpy(m, "fb: ", sizeof(m));
    scat(m, tag, sizeof(m));
    uintptr_t a = (uintptr_t)surface;
    if (!surface) {
        scat(m, " null\n", sizeof(m));
        LOG(m);
        return;
    }
    if (a < 0x30000000u || a >= 0x32000000u) {
        scat(m, " pointer outside G1 RAM\n", sizeof(m));
        LOG(m);
        return;
    }
    unsigned short *hdr = (unsigned short *)surface;
    scat(m, " w=", sizeof(m));
    u2dec(hdr[1], num);
    scat(m, num, sizeof(m));
    scat(m, " h=", sizeof(m));
    u2dec(hdr[2], num);
    scat(m, num, sizeof(m));
    scat(m, " bits=", sizeof(m));
    u2dec(hdr[3], num);
    scat(m, num, sizeof(m));
    scat(m, " pitch=", sizeof(m));
    u2dec(hdr[4], num);
    scat(m, num, sizeof(m));
    if (hdr[3] == 32) {
        unsigned int base = *(unsigned int *)((unsigned char *)surface + 16);
        u2hex(base, 8, hx);
        hx[8] = 0;
        scat(m, " base=0x", sizeof(m));
        scat(m, hx, sizeof(m));
    } else {
        scat(m, " (not a 32-bit surface)", sizeof(m));
    }
    scat(m, "\n", sizeof(m));
    LOG(m);
}

static bool fb_accept(void *surface) {
    if (!surface) return false;
    /* The whole G1 RAM window (kernel, app and buffers) lives in 0x30000000..0x31FFFFFF.
     * Refusing anything outside it turns a bogus pointer shape into the FillRect fallback
     * instead of a data abort. */
    uintptr_t addr = (uintptr_t)surface;
    if (addr < 0x30000000u || addr >= 0x32000000u) return false;
    unsigned short *hdr = (unsigned short *)surface;
    /* LCD_MAGIC starts with SomeVal, x_res, y_res, pixel_bits, bytes_per_line;
     * lcd_surface_t starts with magic, width, height, depth, xsize.  The layout is the same
     * after the first field, but SomeVal/magic differ between firmware builds, so it is not
     * used as a gate -- the geometry below is what identifies a usable 32-bit surface. */
    int w = hdr[1], h = hdr[2], bits = hdr[3], pitch = hdr[4];
    if (w < SCREEN_W || w > 2048 || h < SCREEN_H || h > 2048 || bits != 32) return false;
    if (pitch == 0)
        pitch = w * 4; /* some LCD_MAGIC copies leave bytes_per_line unset */
    else if (pitch < w * 4 || pitch > w * 4 + 4096)
        return false;
    unsigned int base = *(unsigned int *)((unsigned char *)surface + 16);
    uintptr_t baddr = (uintptr_t)base;
    if ((base & 3u) || baddr < 0x30000000u || baddr >= 0x32000000u) return false;
    g_fb.base = (unsigned int *)base;
    g_fb.stride = pitch / 4;
    g_fb.ready = true;
    /* Keep the firmware's own colour state sensible for the rare Printf/WriteString
     * (boot trace), even though our drawing bypasses those helpers. */
    rgbSetColor(0x111827);
    rgbSetBkColor(0xFFFFFF);
    return true;
}

static void fb_init() {
#if defined(__arm__) && !defined(FM_NO_FB)
    unsigned char *p = (unsigned char *)GetActiveLCD();
    if (!p) {
        LOG("fb: GetActiveLCD returned null, using FillRect\n");
        return;
    }
    /* Three shapes are seen in the wild: lcd_t* (surface at +0), LCD_MAGIC* (direct),
     * and LCD_MAGIC** (the older samples).  Try the value itself first, then the value it
     * points to.  fb_accept() validates geometry and range, so a wrong shape is rejected
     * without touching a bad framebuffer. */
    fb_log_candidate("lcd", p);
    if (fb_accept(p)) {
        LOG("fb: direct surface accepted\n");
        return;
    }
    uintptr_t paddr = (uintptr_t)p;
    if (paddr >= 0x30000000u && paddr < 0x32000000u) {
        uintptr_t q = *(uintptr_t *)p;
        fb_log_candidate("indirect", (void *)q);
        if (fb_accept((void *)q)) {
            LOG("fb: indirect surface accepted\n");
            return;
        }
    }
    LOG("fb: no usable 32-bit surface, using FillRect\n");
#endif
}

/* Drawing clip, in screen pixels.  The list panes set it to their content area so a
 * pixel-scrolled row is cut at the header/status instead of painting over them. */
static int g_clip_x0 = 0, g_clip_y0 = 0;
static int g_clip_x1 = SCREEN_W - 1, g_clip_y1 = SCREEN_H - 1;

static void reset_clip() {
    g_clip_x0 = 0;
    g_clip_y0 = 0;
    g_clip_x1 = SCREEN_W - 1;
    g_clip_y1 = SCREEN_H - 1;
}

static void set_clip(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) {
        g_clip_x1 = g_clip_x0 - 1;
        g_clip_y1 = g_clip_y0 - 1;
        return;
    }
    int x1 = x + w - 1, y1 = y + h - 1;
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x1 >= SCREEN_W) x1 = SCREEN_W - 1;
    if (y1 >= SCREEN_H) y1 = SCREEN_H - 1;
    g_clip_x0 = x;
    g_clip_y0 = y;
    g_clip_x1 = x1;
    g_clip_y1 = y1;
}

/* Fill a clipped span with the current ink colour (g_color / rgbSetColor). */
static void fill_span(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    int x1 = x + w - 1, y1 = y + h - 1;
    if (x < g_clip_x0) x = g_clip_x0;
    if (y < g_clip_y0) y = g_clip_y0;
    if (x1 > g_clip_x1) x1 = g_clip_x1;
    if (y1 > g_clip_y1) y1 = g_clip_y1;
    if (x > x1 || y > y1) return;
    if (g_fb.ready) {
        unsigned int c = 0xFF000000u | ((unsigned int)g_color & 0xFFFFFFu);
        for (int yy = y; yy <= y1; ++yy) {
            unsigned int *row = g_fb.base + yy * g_fb.stride;
            for (int xx = x; xx <= x1; ++xx) row[xx] = c;
        }
        return;
    }
    FillRect((short)x, (short)y, (short)x1, (short)y1, 0);
}

static inline void set_ink(int color) {
    g_color = color;
    if (!g_fb.ready) rgbSetColor(color);
}

static void fill_rect(int x, int y, int w, int h, int color) {
    if (w <= 0 || h <= 0) return;
    set_ink(color);
    fill_span(x, y, w, h);
}

/* Glyph lookup in the GB2312 table (7445 sorted entries). */
static const gb_glyph_t *gb_glyph_of(unsigned int cp) {
    int lo = 0, hi = GB_HAN_COUNT - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        unsigned int t = gb2312_han[mid].cp;
        if (cp < t) {
            hi = mid - 1;
        } else if (cp > t) {
            lo = mid + 1;
        } else {
            return &gb2312_han[mid];
        }
    }
    return 0;
}

/* Glyph lookup: binary search over the sorted Unifont subset. */
static const uf_glyph_t *glyph_of(unsigned int cp) {
    int lo = 0, hi = UF_COUNT - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        unsigned int t = uf_table[mid].cp;
        if (cp < t) {
            hi = mid - 1;
        } else if (cp > t) {
            lo = mid + 1;
        } else {
            return &uf_table[mid];
        }
    }
    return 0;
}

/* Draw one Unifont glyph (rows are MSB first, `w` is 8 or 16 px).  The caller selects the
 * ink colour once per line, so this does not touch rgbSetColor in a loop. */
static void draw_glyph_at(int x, int top, const uf_glyph_t *g) {
    if (!g) return;
    for (int r = 0; r < g->n; ++r) {
        unsigned int bits = g->rows[r];
        int y = top + g->off + r;
        if (!bits || y < 0 || y >= SCREEN_H) continue;
        int c = 0;
        while (c < g->w) {
            if (!((bits >> (15 - c)) & 1)) {
                ++c;
                continue;
            }
            int c2 = c;
            while (c2 + 1 < g->w && ((bits >> (15 - (c2 + 1))) & 1)) ++c2;
            fill_span(x + c, y, c2 - c + 1, 1);
            c = c2 + 1;
        }
    }
}

/* Placeholder for codepoints outside the subset. */
static void draw_missing(int x, int top, int adv, int color) {
    fill_rect(x + 2, top + 3, adv - 4, 1, color);
    fill_rect(x + 2, top + 13, adv - 4, 1, color);
    fill_rect(x + 2, top + 3, 1, 11, color);
    fill_rect(x + adv - 3, top + 3, 1, 11, color);
}

/* Advance for one decoded codepoint: 8 px for the half-width ASCII face, 16 px for wide
 * glyphs. */
static int char_adv_cp(unsigned int cp) {
    if (cp == 0x3000) return FULL_ADV; /* ideographic space (blank, not in the tables) */
    const uf_glyph_t *g = glyph_of(cp);
    if (g) return g->w;
    if (gb_glyph_of(cp)) return FULL_ADV;
    return HALF_ADV;
}

/* Advance: 8 px for the half-width ASCII face, 16 px for wide glyphs. */
static int char_adv(const char *s, int *used) {
    return char_adv_cp(utf8_next(s, used));
}

static int text_width(const char *s) {
    int w = 0, used;
    for (int i = 0; s[i];) {
        w += char_adv(s + i, &used);
        i += used;
    }
    return w;
}

/* Width of a byte range (viewer lines are stored as ranges into the chunk buffer, not as
 * NUL-terminated strings).  `gb` selects GB2312 instead of UTF-8. */
static int text_width_n(const unsigned char *s, int n, bool gb) {
    int w = 0, i = 0;
    while (i < n) {
        unsigned int cp;
        int used = 1;
        if (gb && s[i] < 0x80) {
            cp = s[i];
        } else if (gb) {
            cp = gb2312_decode(s + i, &used);
        } else {
            cp = utf8_next((const char *)(s + i), &used);
        }
        if (used < 1) used = 1;
        if (i + used > n) used = n - i;
        i += used;
        if (cp == '\n' || cp == '\r') continue;
        w += char_adv_cp(cp);
    }
    return w;
}

/* Draw a byte range of text; `top` is the top of the 17 px cell.  Glyphs completely left
 * of the clip are skipped without touching the framebuffer, which is what makes horizontal
 * pixel scrolling of a very long line cheap. */
static int draw_text_n(int x, int top, const unsigned char *s, int n, bool gb, int color) {
    int cx = x;
    int i = 0;
    set_ink(color);
    while (i < n) {
        unsigned int cp;
        int used = 1;
        if (gb && s[i] < 0x80) {
            cp = s[i];
        } else if (gb) {
            cp = gb2312_decode(s + i, &used);
        } else {
            cp = utf8_next((const char *)(s + i), &used);
        }
        if (used < 1) used = 1;
        if (i + used > n) used = n - i;
        i += used;
        if (cp == '\n' || cp == '\r') continue;
        /* Blank glyphs have no ink, so the font generator leaves them out of the table;
         * without this they fell through to the "missing" box. */
        if (cp == ' ' || cp == 0x3000) {
            cx += (cp == ' ') ? HALF_ADV : FULL_ADV;
            continue;
        }
        int adv = char_adv_cp(cp);
        if (cx + adv <= g_clip_x0) {
            cx += adv;
            continue;
        }
        if (cx > g_clip_x1) break;
        const uf_glyph_t *g = glyph_of(cp);
        if (g) {
            draw_glyph_at(cx, top, g);
            cx += g->w;
        } else {
            const gb_glyph_t *gbt = gb_glyph_of(cp);
            if (gbt) {
                for (int r = 0; r < gbt->n; ++r) {
                    unsigned int bits = gbt->rows[r];
                    int y = top + gbt->off + r;
                    if (!bits || y < 0 || y >= SCREEN_H) continue;
                    int c = 0;
                    while (c < 16) {
                        if (!((bits >> (15 - c)) & 1)) {
                            ++c;
                            continue;
                        }
                        int c2 = c;
                        while (c2 + 1 < 16 && ((bits >> (15 - (c2 + 1))) & 1)) ++c2;
                        fill_span(cx + c, y, c2 - c + 1, 1);
                        c = c2 + 1;
                    }
                }
                cx += FULL_ADV;
            } else {
                draw_missing(cx, top, HALF_ADV, color);
                cx += HALF_ADV;
            }
        }
    }
    return cx - x;
}

/* Draw one NUL-terminated line of UTF-8 text. */
static int draw_text(int x, int top, const char *s, int color) {
    return draw_text_n(x, top, (const unsigned char *)s, slen(s), false, color);
}

/* Truncate `s` to max_w pixels, appending `suffix` (port of fit_text). */
static void fit_text(const char *s, int max_w, const char *suffix, char *out, int cap) {
    out[0] = 0;
    if (max_w <= 0) return;
    if (text_width(s) <= max_w) {
        scpy(out, s, cap);
        return;
    }
    int budget = max_w - text_width(suffix);
    if (budget < HALF_ADV) {
        scpy(out, suffix, cap);
        return;
    }
    int w = 0, i = 0, best = -1;
    while (s[i]) {
        int used;
        int adv = char_adv(s + i, &used);
        if (w + adv > budget) break;
        w += adv;
        i += used;
        if (s[i]) best = i; /* never end on a complete string (it already fits) */
    }
    if (best <= 0) {
        scpy(out, suffix, cap);
        return;
    }
    int m = best < cap - 4 ? best : cap - 4;
    for (int k = 0; k < m; ++k) out[k] = s[k];
    out[m] = 0;
    scat(out, suffix, cap);
}

/* Keep the END of `s` within max_w pixels, prefixing `prefix` when something was cut.
 * Paths read best this way: the directory you are in is the part that matters. */
static void fit_tail(const char *s, int max_w, const char *prefix, char *out, int cap) {
    out[0] = 0;
    if (max_w <= 0) return;
    if (text_width(s) <= max_w) {
        scpy(out, s, cap);
        return;
    }
    int budget = max_w - text_width(prefix);
    int i = 0;
    while (s[i]) {
        int used;
        char_adv(s + i, &used);
        i += used;
        if (text_width(s + i) <= budget) break;
    }
    scpy(out, prefix, cap);
    scat(out, s + i, cap);
}

/* ============================================================================
 * 7. Dual pane layout (MT Manager style)
 *
 *   +-------------------+--+-------------------+
 *   | C:\APPS  (active) |  | C:\     (idle)    |  header: one path bar per pane
 *   |[] folder        | |  |[] folder          |
 *   |== file.txt =====| |  |   file.txt        |  rows: icon + name, scrollbar
 *   |   ...             |  |   ...             |
 *   +-------------------+--+-------------------+
 *   | 3/12 file.txt               1.5K  date   |  status bar: the active selection
 *   +------------------------------------------+
 *
 * Both panes are complete browsers (own directory, cursor and scroll).  left/right picks a
 * pane, and copy/move always go from the active pane into the other pane's directory.
 * ============================================================================ */
#define PANE_GAP 2
#define PANE_W ((SCREEN_W - PANE_GAP) / 2) /* 159 px: ~19 ASCII or 9 CJK cells */
#define ICON_W 15                          /* icon cell in front of every name */
#define SCROLL_W 3                         /* scrollbar strip at the pane's right edge */
#define MENU_COUNT 7                       /* items in the item long-press menu */
#define HEADER_MENU_COUNT 4                /* items in the header long-press menu */

/* Pane colours live in the palette at the top of the file (COL_HEAD_IDLE etc.). */

/* ============================================================================
 * 8. The file browser
 * ============================================================================ */
enum Mode { MODE_LIST, MODE_VIEW, MODE_INFO, MODE_MENU, MODE_ABOUT, MODE_INPUT, MODE_MSG, MODE_HELP };

/* One side of the dual pane view. */
struct Panel {
    Fs fs;
    int sel;
    int scroll_y; /* pixel scroll offset inside the pane's list */
    Panel() {
        sel = 0;
        scroll_y = 0;
    }
};

struct Browser {
    Panel pane[2];
    int active; /* 0 = left, 1 = right */
    Input in;

    Mode mode;
    Mode back_mode;

    /* layout */
    int text_h;
    int row_h;
    int header_h;
    int status_h;
    int list_top;
    int list_bottom;
    int list_view_bottom; /* list_top + nrows*row_h: the pixel-scrolled viewport */
    int nrows;

    /* viewer state */
    char vname[MAX_NAME];
    char vfull[MAX_PATH];
    unsigned int vsize;
    unsigned int vwin_off; /* file offset of vbuf[0] */
    unsigned int vwin_len; /* bytes loaded in vbuf */
    bool vwhole;           /* the buffer holds the complete file */
    bool vgb;              /* decode the window as GB2312 instead of UTF-8 */
    int vscroll_y;         /* pixel scroll offset (no line wrapping) */
    int vxoff;             /* horizontal pixel scroll */
    int vmax_w;            /* widest loaded line, for clamping vxoff */
    int vline_base;        /* file line number of the first loaded line, 0-based */
    bool vhex;             /* the window is shown as a hex dump: no gutter */
    struct VLine {
        unsigned short off;
        unsigned short len;
    };
    unsigned char vbuf[VIEW_BUF_MAX + 16];
    VLine vlines[VIEW_LINE_CAP];
    int nvlines;
    /* Draggable scrollbar at the right edge. */
    bool sb_drag;
    int sb_grab;

    /* info page (always about the active pane) */
    int info_idx;

    /* help page (any key returns to the listing) */
    bool help_mode;

    /* On pressed inside a modal dialog: the main loop exits as soon as it regains control */
    bool quit_req;

    /* context menu opened by a long press (item menu or header menu) */
    int menu_kind; /* 0 = item menu, 1 = header menu */
    int menu_target;
    int menu_sel;
    int menu_x, menu_y, menu_w, menu_h;
    char menu_name[MAX_NAME];

    /* touch gesture state (pixel scrolling, tap, long press) */
    int touch_start_x, touch_start_y;
    int touch_last_x, touch_last_y;
    int touch_pane;
    int touch_idx;
    bool touch_in_list;
    bool touch_in_header;
    bool touch_was_active;
    bool touch_was_selected;
    bool touch_active;
    bool touch_moved;
    bool touch_long_fired;
    bool touch_suppress_up;
    int touch_hold_ms;

    /* message dialog: title, optional detail line, hint */
    char msg_title[128];
    char msg_detail[MAX_PATH + 16];
    char msg_hint[96];
    int msg_timeout_ms;

    /* text input dialog */
    char in_prompt[64];
    char in_text[MAX_NAME];
    int in_len;
    bool in_ok;

    Browser() {
        active = 0;
        mode = MODE_LIST;
        back_mode = MODE_LIST;
        vwin_off = 0;
        vwin_len = 0;
        vwhole = false;
        vgb = false;
        vscroll_y = 0;
        vxoff = 0;
        vmax_w = 0;
        vline_base = 0;
        vhex = false;
        nvlines = 0;
        sb_drag = false;
        sb_grab = 0;
        vname[0] = 0;
        vfull[0] = 0;
        info_idx = -1;
        help_mode = false;
        quit_req = false;
        menu_kind = 0;
        menu_target = -1;
        menu_sel = 0;
        menu_x = menu_y = menu_w = menu_h = 0;
        menu_name[0] = 0;
        touch_start_x = touch_start_y = 0;
        touch_last_x = touch_last_y = 0;
        touch_pane = -1;
        touch_idx = -1;
        touch_in_list = false;
        touch_in_header = false;
        touch_was_active = false;
        touch_was_selected = false;
        touch_active = false;
        touch_moved = false;
        touch_long_fired = false;
        touch_suppress_up = false;
        touch_hold_ms = 0;
        msg_title[0] = msg_detail[0] = msg_hint[0] = 0;
        msg_timeout_ms = 0;
        in_len = 0;
        in_ok = false;
        vsize = 0;
        text_h = TEXT_CELL_H;          /* 17 */
        row_h = text_h + 1;            /* 18: a little air between rows */
        header_h = text_h + 2;         /* 19 */
        status_h = text_h + 2;         /* 19 */
        list_top = header_h;
        list_bottom = SCREEN_H - status_h;
        nrows = (list_bottom - list_top) / row_h; /* 11 rows per pane */
        list_view_bottom = list_top + nrows * row_h;
    }

    Panel &cur() { return pane[active]; }
    Panel &oth() { return pane[active ^ 1]; }
    static int pane_x(int p) { return p ? PANE_W + PANE_GAP : 0; }

    /* ---------------- drawing primitives ---------------- */
    void txt(int x, int y, const char *s, int color) { draw_text(x, y, s, color); }

    void txt_fit(int x, int y, const char *s, int max_w, int color) {
        char buf[MAX_PATH * 2];
        fit_text(s, max_w, "~", buf, sizeof(buf));
        txt(x, y, buf, color);
    }

    void txt_right(int right_x, int y, const char *s, int color) {
        int w = text_width(s);
        txt(right_x - w, y, s, color);
    }

    /* ---------------- list view ---------------- */
    int view_h() const { return nrows * row_h; }

    /* Keep the pixel scroll offset inside the rows that exist. */
    void clamp_scroll(Panel &p) {
        int max = p.fs.count * row_h - view_h();
        if (max < 0) max = 0;
        if (p.scroll_y > max) p.scroll_y = max;
        if (p.scroll_y < 0) p.scroll_y = 0;
    }

    void clamp_sel(Panel &p) {
        int n = p.fs.count;
        if (n == 0) {
            p.sel = 0;
            p.scroll_y = 0;
            return;
        }
        if (p.sel < 0) p.sel = 0;
        if (p.sel >= n) p.sel = n - 1;
        int top = p.sel * row_h;
        int bot = top + row_h;
        if (top < p.scroll_y) p.scroll_y = top;
        else if (bot > p.scroll_y + view_h()) p.scroll_y = bot - view_h();
        clamp_scroll(p);
    }

    void scroll_pane(Panel &p, int delta) {
        p.scroll_y += delta;
        clamp_scroll(p);
    }

    /* Small MT-style icons, drawn with FillRect like everything else. */
    void draw_folder_icon(int x, int y) {
        fill_rect(x + 1, y + 4, 6, 2, COL_FOLDER_TAB);
        fill_rect(x + 1, y + 6, 12, 8, COL_FOLDER);
    }

    void draw_file_icon(int x, int y, int bg) {
        fill_rect(x + 2, y + 3, 10, 12, COL_FILE_EDGE);
        fill_rect(x + 3, y + 4, 8, 10, bg);
        fill_rect(x + 4, y + 7, 6, 1, COL_FILE_EDGE);
        fill_rect(x + 4, y + 10, 6, 1, COL_FILE_EDGE);
    }

    void draw_pane(int p) {
        Panel &pn = pane[p];
        bool act = (p == active);
        int x0 = pane_x(p);

        fill_rect(x0, 0, PANE_W, header_h, act ? COL_HEAD : COL_HEAD_IDLE);
        char path[MAX_PATH * 2];
        fit_tail(pn.fs.cwd, PANE_W - 6, "~", path, sizeof(path));
        txt(x0 + 3, 1, path, COL_HEAD_TX);

        bool scrolls = pn.fs.count > nrows;
        int name_w = PANE_W - ICON_W - 4 - (scrolls ? SCROLL_W + 1 : 0);
        int start = pn.scroll_y / row_h;
        int off = pn.scroll_y % row_h;

        /* Repaint one row at a time (background and content in the same pass).  The
         * previous full-screen clear made every redraw flash white; rows are also clipped
         * to the viewport so a partially scrolled row cannot paint over the header. */
        set_clip(x0, list_top, PANE_W, view_h());
        for (int r = 0; r <= nrows; ++r) {
            int y = list_top + r * row_h - off;
            if (y >= list_view_bottom) break;
            int i = start + r;
            bool is_sel = (i >= 0 && i < pn.fs.count && i == pn.sel);
            int row_bg = is_sel ? (act ? COL_SEL : COL_SEL_IDLE) : COL_BG;
            fill_rect(x0, y, PANE_W, row_h, row_bg);
            if (i < 0 || i >= pn.fs.count) continue;
            Entry &it = pn.fs.items[i];
            bool hot = is_sel && act;
            if (it.is_dir) draw_folder_icon(x0 + 1, y);
            else draw_file_icon(x0 + 1, y, row_bg);
            int col = hot ? COL_SEL_TX : (it.is_dir ? COL_DIR : COL_TX);
            txt_fit(x0 + 1 + ICON_W, y + 1, it.name, name_w, col);
        }

        if (pn.fs.count == 0) txt(x0 + 4, list_top + 2, UI_EMPTY_DIR, COL_SZ);

        if (scrolls) {
            int track = view_h();
            int total = pn.fs.count * row_h;
            int thumb = track * track / total;
            if (thumb < 8) thumb = 8;
            int max = total - track;
            int pos = max > 0 ? (track - thumb) * pn.scroll_y / max : 0;
            fill_rect(x0 + PANE_W - SCROLL_W, list_top + pos, SCROLL_W, thumb, COL_SCROLL);
        }
        reset_clip();

        /* the 4 px strip between the last full row and the status bar */
        fill_rect(x0, list_view_bottom, PANE_W, list_bottom - list_view_bottom, COL_BG);
    }

    /* Bottom bar: position, full name and size/date of the active pane's selection. */
    void draw_status() {
        int y = list_bottom;
        fill_rect(0, y, SCREEN_W, status_h, COL_FOOTBG);
        fill_rect(0, y, SCREEN_W, 1, COL_DIVIDER);
        Panel &pn = cur();
        char pos[24], num[12];
        u2dec(pn.fs.count ? (unsigned)(pn.sel + 1) : 0u, pos);
        scat(pos, "/", sizeof(pos));
        u2dec((unsigned)pn.fs.count, num);
        scat(pos, num, sizeof(pos));
        int x = 3;
        txt(x, y + 2, pos, COL_SZ);
        x += text_width(pos) + HALF_ADV;
        if (pn.sel >= pn.fs.count) return;

        Entry &it = pn.fs.items[pn.sel];
        char info[48];
        if (it.is_dir) scpy(info, UI_STATUS_DIR, sizeof(info));
        else human_size(it.size, info, sizeof(info));
        if (it.mtime) {
            char t[24];
            format_mtime(it.mtime, t);
            scat(info, "  ", sizeof(info));
            scat(info, t, sizeof(info));
        }
        int iw = text_width(info);
        txt_right(SCREEN_W - 3, y + 2, info, COL_SZ);
        txt_fit(x, y + 2, it.name, SCREEN_W - 3 - iw - HALF_ADV - x, COL_TX);
    }

    void draw_list() {
        /* No clear_screen: each pane paints every row (including empty tail rows) and
         * the status/divider cover the rest, so a refresh never blanks the panel. */
        draw_pane(0);
        draw_pane(1);
        fill_rect(PANE_W, 0, PANE_GAP, list_bottom, COL_DIVIDER);
        draw_status();
    }

    /* Full screen key guide, shown with the help key / h. */
    void draw_help() {
        fill_rect(0, 0, SCREEN_W, header_h, COL_HEAD);
        txt(3, 1, UI_HELP_TITLE, COL_HEAD_TX);
        const char *const *lines = UI_HELP_LINES;
        const int nlines = (int)(sizeof(UI_HELP_LINES) / sizeof(UI_HELP_LINES[0]));
        int y = header_h;
        for (int i = 0; i < nlines; ++i) {
            if (y + TEXT_CELL_H > SCREEN_H) break;
            fill_rect(0, y, SCREEN_W, TEXT_CELL_H, COL_BG);
            txt(2, y, lines[i], COL_TX);
            y += TEXT_CELL_H;
        }
        if (y < SCREEN_H) fill_rect(0, y, SCREEN_W, SCREEN_H - y, COL_BG);
    }

    /* Two line dialog (title + hint), or three lines when a detail line is set. */
    void draw_dialog(const char *title, const char *detail, const char *hint) {
        bool three = detail && detail[0];
        /* Fixed three-line box: every dialog covers the previous one completely, which
         * matters now that dialogs are overlays and the screen is not cleared. */
        int bw = 300, bh = 2 + 3 * text_h + 8;
        int bx = (SCREEN_W - bw) / 2;
        int by = (SCREEN_H - bh) / 2;
        fill_rect(bx, by, bw, bh, COL_DLGB);
        fill_rect(bx + 2, by + 2, bw - 4, bh - 4, COL_DLG);
        int y = by + 3;
        txt_fit(bx + 6, y, title, bw - 12, COL_TX);
        y += text_h;
        if (three) {
            char d[MAX_PATH * 2];
            fit_tail(detail, bw - 12, "~", d, sizeof(d));
            txt(bx + 6, y, d, COL_DIR);
        }
        y += text_h;
        txt_fit(bx + 6, y, hint, bw - 12, COL_SZ);
    }

    /* Long-press context menus: item menu on a row, header menu on the title bar. */
    static const char *item_menu_label(int i) {
        switch (i) {
        case 0: return UI_MENU_OPEN;
        case 1: return UI_MENU_COPY;
        case 2: return UI_MENU_MOVE;
        case 3: return UI_MENU_RENAME;
        case 4: return UI_MENU_DELETE;
        case 5: return UI_MENU_INFO;
        default: return UI_MENU_CANCEL;
        }
    }

    static const char *header_menu_label(int i) {
        switch (i) {
        case 0: return UI_MENU_SYNC;
        case 1: return UI_MENU_INFO;
        case 2: return UI_MENU_NIGHT;
        default: return UI_MENU_ABOUT;
        }
    }

    int menu_count() const { return menu_kind == 1 ? HEADER_MENU_COUNT : MENU_COUNT; }

    const char *menu_label(int i) const {
        return menu_kind == 1 ? header_menu_label(i) : item_menu_label(i);
    }

    void draw_menu_item(int i) {
        if (i < 0 || i >= menu_count()) return;
        int iy = menu_y + row_h + 2 + i * row_h;
        bool sel = (i == menu_sel);
        fill_rect(menu_x + 2, iy, menu_w - 4, row_h, sel ? COL_SEL : COL_DLG);
        txt(menu_x + 8, iy + 1, menu_label(i), sel ? COL_SEL_TX : COL_TX);
    }

    void draw_menu() {
        int x = menu_x, y = menu_y, w = menu_w, h = menu_h;
        if (w <= 0 || h <= 0) return;
        fill_rect(x + 3, y + 3, w, h, COL_DIVIDER); /* cheap drop shadow */
        fill_rect(x, y, w, h, COL_DLGB);
        fill_rect(x + 1, y + 1, w - 2, h - 2, COL_DLG);
        fill_rect(x + 1, y + 1, w - 2, row_h, COL_HEAD);
        txt_fit(x + 6, y + 1, menu_name, w - 12, COL_HEAD_TX);
        for (int i = 0; i < menu_count(); ++i) draw_menu_item(i);
    }

    /* Fixed line-number gutter for the code viewer. */
    int view_gutter_w() const {
        int n = vline_base + nvlines;
        if (n < 1) n = 1;
        int digits = 1;
        while (n >= 10) {
            n /= 10;
            ++digits;
        }
        if (digits < 3) digits = 3;
        if (digits > 5) digits = 5;
        return 8 + digits * 8;
    }

    int view_body_top() const { return list_top; }
    int view_body_h() const { return SCREEN_H - list_top; }
    int view_text_x() const { return vhex ? 2 : view_gutter_w() + 2; }
    int view_text_w() const {
        int w = SCREEN_W - VIEW_SCROLL_W - 1 - view_text_x();
        return w > 0 ? w : 0;
    }
    int view_content_lines() const {
        if (vhex) return (int)((vwin_len + 7) / 8);
        return nvlines;
    }
    int view_content_h() const { return view_content_lines() * VIEW_LINE_H; }
    int view_max_scroll() const {
        int m = view_content_h() - view_body_h();
        return m > 0 ? m : 0;
    }

    /* Geometry of the scrollbar thumb.  For a complete file the thumb is the fraction of
     * the content that is visible and moves linearly with the pixel scroll; for a windowed
     * file it is the fraction of the file held by the window, and its position follows the
     * window plus the scroll inside it.  Dragging either form seeks. */
    void view_thumb(int *out_h, int *out_y) const {
        int body = view_body_h();
        int minh = VIEW_SCROLL_MIN;
        if (minh > body / 2) minh = body / 2;
        int h, y;
        if (vwhole) {
            int content = view_content_h();
            if (content <= body) {
                h = body;
                y = view_body_top();
            } else {
                h = (int)((long long)body * body / content);
                if (h < minh) h = minh;
                int maxs = content - body;
                y = view_body_top() + (int)((long long)(body - h) * vscroll_y / maxs);
            }
        } else {
            unsigned int total = vsize ? vsize : 1;
            h = (int)((unsigned long long)body * vwin_len / total);
            if (h < minh) h = minh;
            if (h > body) h = body;
            unsigned long long pos = vwin_off;
            int ch = view_content_h();
            if (ch > body && vwin_len)
                pos += (unsigned long long)vwin_len * (unsigned int)vscroll_y / (unsigned int)ch;
            if (pos > total) pos = total;
            y = view_body_top() + (int)((unsigned long long)(body - h) * pos / total);
        }
        *out_h = h;
        *out_y = y;
    }

    void view_scroll_thumb(int y, int grab) {
        int th, ty;
        view_thumb(&th, &ty);
        int body = view_body_h();
        int travel = body - th;
        if (travel <= 0) return;
        int pos = y - grab - view_body_top();
        if (pos < 0) pos = 0;
        if (pos > travel) pos = travel;
        if (vwhole) {
            int maxs = view_max_scroll();
            vscroll_y = (int)((long long)maxs * pos / travel);
        } else if (pos >= travel) {
            /* The bottom of the track means the end of the file, not the empty byte
             * just past it: load the last window and scroll to its end. */
            unsigned int chunk = vhex ? VIEW_HEX_CHUNK : VIEW_BUF_MAX;
            unsigned int off = vsize > chunk ? vsize - chunk : 0;
            view_load_chunk(off);
            vscroll_y = view_max_scroll();
        } else if (pos <= 0) {
            view_load_chunk(0);
            vscroll_y = 0;
        } else {
            unsigned int total = vsize ? vsize : 1;
            unsigned int target = (unsigned int)((unsigned long long)total * pos / travel);
            if (target >= total && total) target = total - 1;
            if (target >= vwin_off && target < vwin_off + vwin_len) {
                int ch = view_content_h();
                int bodyh = view_body_h();
                if (ch > bodyh && vwin_len)
                    vscroll_y = (int)((unsigned long long)(target - vwin_off) * ch / vwin_len);
                else
                    vscroll_y = 0;
            } else {
                view_load_chunk(target);
                vscroll_y = 0;
            }
        }
        view_clamp(false);
    }

    /* Load a window at `off` without resetting the scroll position; the caller decides
     * where the viewport should start afterwards. */
    void view_parse() {
        nvlines = 0;
        vmax_w = 0;
        int n = (int)vwin_len;
        int i = 0;
        while (i < n && nvlines < VIEW_LINE_CAP) {
            int start = i;
            while (i < n && vbuf[i] != '\n') ++i;
            int end = i;
            if (end > start && vbuf[end - 1] == '\r') --end;
            int len = end - start;
            if (len > 65535) len = 65535; /* a 64 KB single-line file still fits the index */
            vlines[nvlines].off = (unsigned short)start;
            vlines[nvlines].len = (unsigned short)len;
            int w = text_width_n(vbuf + start, len, vgb);
            if (w > vmax_w) vmax_w = w;
            ++nvlines;
            if (i < n) ++i;
        }
        /* Too many lines for the index: only this prefix is addressable.  It still ends
         * on a line boundary, so the next window starts with the following line. */
        if (i < n) vwin_len = (unsigned int)i;
    }

    void view_load_at(unsigned int off) {
        if (off > vsize) off = vsize;
        unsigned int want = vsize - off;
        if (want > VIEW_BUF_MAX) want = VIEW_BUF_MAX;
        int n = want ? cur().fs.read_chunk(vfull, off, want, vbuf) : 0;
        if (n < 0) n = 0;
        vwin_off = off;
        vwin_len = (unsigned int)n;
        vhex = false;
        nvlines = 0;
        vmax_w = 0;
        if (n <= 0) {
            vwhole = (vwin_off == 0 && vsize == 0);
            vline_base = 0;
            return;
        }
        if (off == 0) vgb = !is_utf8(vbuf, n);
        vline_base = vwin_off ? cur().fs.count_lines_before(vfull, vwin_off) : 0;
        view_parse();
        vwhole = (vwin_off == 0 && vwin_len == vsize);
    }

    void view_load_hex_at(unsigned int off) {
        if (off > vsize) off = vsize;
        off &= ~7u; /* keep 8-byte hex rows aligned when seeking */
        unsigned int want = vsize - off;
        if (want > VIEW_HEX_CHUNK) want = VIEW_HEX_CHUNK;
        int n = want ? cur().fs.read_chunk(vfull, off, want, vbuf) : 0;
        if (n < 0) n = 0;
        vwin_off = off;
        vwin_len = (unsigned int)n;
        vwhole = (off == 0 && vwin_len == vsize);
        vhex = true;
        nvlines = 0;
        vmax_w = 0;
        vline_base = 0;
    }

    void view_load_chunk(unsigned int off) {
        if (vhex)
            view_load_hex_at(off);
        else
            view_load_at(off);
    }

    void view_clamp(bool slide = true) {
        int body_h = view_body_h();
        int content_h = view_content_h();
        int maxy = content_h - body_h;
        if (maxy < 0) maxy = 0;

        /* Dragging past the top/bottom of a window loads the neighbouring window, so a
         * large file scrolls continuously instead of stopping at a chunk boundary.  A
         * scrollbar seek passes slide=false: it already loaded the window it wanted and
         * must not slide to the next one just because the byte-to-pixel mapping lands near
         * the edge. */
        for (int guard = 0; slide && guard < 6; ++guard) {
            if (vscroll_y > maxy && !vwhole) {
                unsigned int next = vwin_off + vwin_len;
                if (vwin_len == 0 || next >= vsize) break;
                view_load_chunk(next);
                vscroll_y = 0;
                content_h = view_content_h();
                maxy = content_h - body_h;
                if (maxy < 0) maxy = 0;
                continue;
            }
            if (vscroll_y < 0 && !vwhole && vwin_off > 0) {
                unsigned int prev = vwin_off > VIEW_BUF_MAX ? vwin_off - VIEW_BUF_MAX : 0;
                view_load_chunk(prev);
                content_h = view_content_h();
                int nmax = content_h - body_h;
                if (nmax < 0) nmax = 0;
                vscroll_y = nmax;
                maxy = nmax;
                continue;
            }
            break;
        }
        if (vscroll_y > maxy) vscroll_y = maxy;
        if (vscroll_y < 0) vscroll_y = 0;

        int maxx = vhex ? 0 : vmax_w - view_text_w() + 8;
        if (maxx < 0) maxx = 0;
        if (vxoff > maxx) vxoff = maxx;
        if (vxoff < 0) vxoff = 0;
    }

    void draw_view_scrollbar(int body_top, int body_h) {
        int x = SCREEN_W - VIEW_SCROLL_W;
        fill_rect(x, body_top, VIEW_SCROLL_W, body_h, COL_HEAD);
        fill_rect(x, body_top, 1, body_h, COL_DIVIDER);
        int th, ty;
        view_thumb(&th, &ty);
        fill_rect(x + 1, ty, VIEW_SCROLL_W - 2, th, COL_SCROLL_THUMB);
    }

    /* Format one hex row (8 bytes) into `out`; returns its length. */
    int hex_row(int row, char *out, int cap) {
        (void)cap;
        int p = 0;
        unsigned int base = vwin_off + (unsigned int)row * 8;
        u2hex(base & 0xFFFF, 4, out + p);
        p += 4;
        out[p++] = ' ';
        int off = row * 8;
        int cnt = (int)vwin_len - off;
        if (cnt > 8) cnt = 8;
        for (int k = 0; k < 8; ++k) {
            if (k < cnt) {
                u2hex(vbuf[off + k], 2, out + p);
                p += 2;
            } else {
                out[p++] = ' ';
                out[p++] = ' ';
            }
            if (k < 7) out[p++] = ' ';
        }
        out[p++] = ' ';
        for (int k = 0; k < cnt; ++k) {
            unsigned char b = vbuf[off + k];
            out[p++] = (b >= 32 && b < 127) ? (char)b : '.';
        }
        out[p] = 0;
        return p;
    }

    void draw_view() {
        fill_rect(0, 0, SCREEN_W, header_h, COL_HEAD);
        char head[160];
        scpy(head, vname, sizeof(head));
        scat(head, "  [", sizeof(head));
        char num[24];
        u2dec(vwin_off, num);
        scat(head, num, sizeof(head));
        scat(head, "/", sizeof(head));
        u2dec(vsize, num);
        scat(head, num, sizeof(head));
        scat(head, "]", sizeof(head));
#ifdef FM_KEY_DEBUG
        /* Build marker: the debug build shows "v2" in the viewer header so it is obvious
         * whether the new ELF is the one running (an old image has no scrollbar either). */
        txt_fit(3, 1, head, SCREEN_W - 6 - 20, COL_HEAD_TX);
        txt_right(SCREEN_W - 4, 1, "v2", COL_SZ);
#else
        txt_fit(3, 1, head, SCREEN_W - 6, COL_HEAD_TX);
#endif

        int body_top = view_body_top();
        int body_h = view_body_h();
        int gw = vhex ? 0 : view_gutter_w();
        fill_rect(0, body_top, SCREEN_W, body_h, COL_BG);
        if (!vhex) {
            fill_rect(0, body_top, gw, body_h, COL_FOOTBG);
            fill_rect(gw - 1, body_top, 1, body_h, COL_DIVIDER);
        }
        draw_view_scrollbar(body_top, body_h);

        int tx = view_text_x();
        int tw = view_text_w();
        int vrows = body_h / VIEW_LINE_H + 2;
        int start = vscroll_y / VIEW_LINE_H;
        int off = vscroll_y % VIEW_LINE_H;

        /* Code: no wrapping.  vxoff moves the line under the clipped text viewport; the
         * gutter and scrollbar never move.  Hex rows are generated on the fly from the
         * loaded bytes, so a 4 KB chunk needs no line table. */
        set_clip(tx, body_top, tw, body_h);
        if (vhex) {
            int rows = view_content_lines();
            if (rows == 0) {
                txt(tx, body_top, UI_VIEW_EMPTY, COL_TX);
            } else {
                for (int r = 0; r < vrows; ++r) {
                    int y = body_top + r * VIEW_LINE_H - off;
                    if (y >= SCREEN_H) break;
                    int i = start + r;
                    if (i >= rows) break;
                    char line[64];
                    int len = hex_row(i, line, sizeof(line));
                    draw_text_n(tx, y, (const unsigned char *)line, len, false, COL_TX);
                }
            }
        } else {
            if (nvlines == 0) {
                txt(tx, body_top, UI_VIEW_EMPTY, COL_TX);
            } else {
                for (int r = 0; r < vrows; ++r) {
                    int y = body_top + r * VIEW_LINE_H - off;
                    if (y >= SCREEN_H) break;
                    int i = start + r;
                    if (i >= nvlines) break;
                    VLine &ln = vlines[i];
                    draw_text_n(tx - vxoff, y, vbuf + ln.off, ln.len, vgb, COL_TX);
                }
            }
        }
        reset_clip();

        if (!vhex && nvlines > 0) {
            set_clip(0, body_top, gw - 1, body_h);
            for (int r = 0; r < vrows; ++r) {
                int y = body_top + r * VIEW_LINE_H - off;
                if (y >= SCREEN_H) break;
                int i = start + r;
                if (i >= nvlines) break;
                char ln[16];
                u2dec((unsigned)(vline_base + i + 1), ln);
                int w = text_width(ln);
                txt(gw - 4 - w, y, ln, COL_SZ);
            }
            reset_clip();
        }
    }

    void draw_info() {
        fill_rect(0, 0, SCREEN_W, header_h, COL_HEAD);
        txt(3, 1, UI_INFO_TITLE, COL_HEAD_TX);
        /* No bottom status bar on the info page: use the full height for a clean page. */
        for (int y = list_top; y < SCREEN_H; y += row_h) {
            int h = SCREEN_H - y;
            fill_rect(0, y, SCREEN_W, h < row_h ? h : row_h, COL_BG);
        }
        Fs &fs = cur().fs;
        if (info_idx < 0 || info_idx >= fs.count) {
            txt(4, list_top, UI_INFO_NONE, COL_TX);
        } else {
            Entry &it = fs.items[info_idx];
            char full[MAX_PATH];
            fs.path_of(it.name, full, MAX_PATH);
            char line[MAX_PATH * 2];
            char num[32];
            int y = list_top + 2;

            scpy(line, UI_INFO_NAME, sizeof(line));
            scat(line, it.name, sizeof(line));
            txt_fit(4, y, line, SCREEN_W - 8, COL_TX);
            y += row_h;

            scpy(line, UI_INFO_PATH, sizeof(line));
            scat(line, full, sizeof(line));
            txt_fit(4, y, line, SCREEN_W - 8, COL_TX);
            y += row_h;

            char sz[24];
            human_size(it.size, sz, sizeof(sz));
            scpy(line, UI_INFO_SIZE, sizeof(line));
            scat(line, sz, sizeof(line));
            scat(line, " (", sizeof(line));
            u2dec(it.size, num);
            scat(line, num, sizeof(line));
            scat(line, "B)", sizeof(line));
            txt_fit(4, y, line, SCREEN_W - 8, COL_TX);
            y += row_h;

            scpy(line, UI_INFO_TIME, sizeof(line));
            format_mtime(it.mtime, num);
            scat(line, num, sizeof(line));
            txt_fit(4, y, line, SCREEN_W - 8, COL_TX);
            y += row_h;

            scpy(line, UI_INFO_ATTR, sizeof(line));
            attr_str(it.attr, num);
            scat(line, num, sizeof(line));
            txt_fit(4, y, line, SCREEN_W - 8, COL_TX);
            y += row_h;

            scpy(line, UI_INFO_TYPE, sizeof(line));
            scat(line, it.is_dir ? UI_INFO_DIR : UI_INFO_FILE, sizeof(line));
            txt_fit(4, y, line, SCREEN_W - 8, COL_TX);
        }
    }

    /* About: one centred box with the product line and the real compile date. */
    void draw_about() {
        fill_rect(0, 0, SCREEN_W, SCREEN_H, COL_BG);
        int bw = 280, bh = 64;
        int bx = (SCREEN_W - bw) / 2;
        int by = (SCREEN_H - bh) / 2;
        fill_rect(bx + 3, by + 3, bw, bh, COL_DIVIDER);
        fill_rect(bx, by, bw, bh, COL_DLGB);
        fill_rect(bx + 2, by + 2, bw - 4, bh - 4, COL_DLG);

        char line[64];
        scpy(line, UI_ABOUT_TEAM, sizeof(line));
        int w = text_width(line);
        txt((SCREEN_W - w) / 2, by + 10, line, COL_TX);

        /* __DATE__ is "Mmm dd yyyy"; make the box say yyyy-mm-dd. */
        const char *d = __DATE__;
        static const char months[] = "JanFebMarAprMayJunJulAugSepOctNovDec";
        int mon = 0;
        for (int i = 0; i < 12; ++i) {
            if (d[0] == months[i * 3] && d[1] == months[i * 3 + 1] &&
                d[2] == months[i * 3 + 2]) {
                mon = i + 1;
                break;
            }
        }
        int day = (d[4] == ' ') ? (d[5] - '0')
                                : (d[4] - '0') * 10 + (d[5] - '0');
        int year = (d[7] - '0') * 1000 + (d[8] - '0') * 100 +
                   (d[9] - '0') * 10 + (d[10] - '0');
        char bd[16];
        u2dec((unsigned)year, bd);
        int p = slen(bd);
        bd[p++] = '-';
        u2dec2p((unsigned)mon, bd + p);
        p += 2;
        bd[p++] = '-';
        u2dec2p((unsigned)day, bd + p);
        p += 2;
        bd[p] = 0;

        scpy(line, UI_ABOUT_BUILD, sizeof(line));
        scat(line, bd, sizeof(line));
        w = text_width(line);
        txt((SCREEN_W - w) / 2, by + 10 + text_h, line, COL_TX);
    }

    bool on_key_about(unsigned k, bool *quit) {
        if (k == DK_ON) {
            *quit = true;
            return true;
        }
        mode = MODE_LIST;
        return true;
    }

    /* Two decimal digits with a leading zero. */
    static void u2dec2p(unsigned int v, char *out) {
        out[0] = (char)('0' + (v / 10) % 10);
        out[1] = (char)('0' + v % 10);
        out[2] = 0;
    }

    /* FAT DATE/DATE packed timestamp (D16 | T16) printed in decimal. */
    static void format_mtime(unsigned int mtime, char *out) {
        unsigned int date = (mtime >> 16) & 0xFFFF;
        unsigned int time = mtime & 0xFFFF;
        unsigned int y = ((date >> 9) & 0x7F) + 1980;
        unsigned int mo = (date >> 5) & 0xF;
        unsigned int d = date & 0x1F;
        unsigned int h = (time >> 11) & 0x1F;
        unsigned int mi = (time >> 5) & 0x3F;
        char b[8];
        u2dec(y, out);          /* decimal year, e.g. 2026 */
        int n = slen(out);
        out[n++] = '-';
        u2dec2p(mo, b);
        out[n++] = b[0];
        out[n++] = b[1];
        out[n++] = '-';
        u2dec2p(d, b);
        out[n++] = b[0];
        out[n++] = b[1];
        out[n++] = ' ';
        u2dec2p(h, b);
        out[n++] = b[0];
        out[n++] = b[1];
        out[n++] = ':';
        u2dec2p(mi, b);
        out[n++] = b[0];
        out[n++] = b[1];
        out[n] = 0;
    }

    static void attr_str(unsigned char attr, char *out) {
        out[0] = (attr & 0x10) ? 'D' : '-';
        out[1] = (attr & 0x01) ? 'R' : '-';
        out[2] = (attr & 0x02) ? 'H' : '-';
        out[3] = (attr & 0x04) ? 'S' : '-';
        out[4] = (attr & 0x20) ? 'A' : '-';
        out[5] = 0;
    }

    void redraw() {
        if (help_mode) {
            draw_help();
            return;
        }
        switch (mode) {
        case MODE_VIEW: draw_view(); break;
        case MODE_INFO: draw_info(); break;
        case MODE_MENU: draw_menu(); break;
        case MODE_ABOUT: draw_about(); break;
        case MODE_INPUT: draw_input(); break;
        case MODE_MSG: draw_msg(); break;
        case MODE_HELP: draw_help(); break;
        default: draw_list(); break;
        }
    }

    /* ---------------- viewer ---------------- */
    static bool looks_binary(const unsigned char *d, int n) {
        if (n <= 0) return false;
        int bad = 0;
        for (int i = 0; i < n; ++i) {
            unsigned char b = d[i];
            if (b == 0 || (b < 32 && b != 9 && b != 10 && b != 13)) ++bad;
        }
        return bad * 100 > n * 3;
    }

    /* Extensions that are always previewed as code, even if a byte heuristic would call
     * the chunk binary (a .py file is what the user asked to edit, not a hex blob). */
    static bool force_text_name(const char *name) {
        int n = slen(name);
        int dot = -1;
        for (int i = 0; i < n; ++i)
            if (name[i] == '.') dot = i;
        if (dot < 0) return false;
        const char *e = name + dot + 1;
        static const char *const exts[] = {"py", "pyw", "c", "h", "cpp", "hpp",
                                           "lua", "txt", "md", "json", "ini",
                                           "csv", "log", "sh"};
        for (int k = 0; k < (int)(sizeof(exts) / sizeof(exts[0])); ++k) {
            const char *x = exts[k];
            int i = 0;
            while (e[i] && x[i] && lower(e[i]) == x[i]) ++i;
            if (!e[i] && !x[i]) return true;
        }
        return false;
    }

    void view_load() {
        vwin_off = 0;
        vwin_len = 0;
        vwhole = false;
        vscroll_y = 0;
        vxoff = 0;
        vmax_w = 0;
        vline_base = 0;
        vhex = false;
        nvlines = 0;
        sb_drag = false;
        sb_grab = 0;
        if (vsize == 0) return;

        /* A small probe decides text vs. hex before committing the whole window. */
        unsigned char probe[2080];
        int pn = cur().fs.read_chunk(vfull, 0, 2048, probe);
        if (pn <= 0) return;
        if (!force_text_name(vname) && looks_binary(probe, pn)) {
            view_load_hex_at(0);
        } else {
            vgb = !is_utf8(probe, pn);
            view_load_at(0);
        }
        view_clamp();
#ifdef FM_KEY_DEBUG
        {
            char m[192], num[16];
            scpy(m, "view open ", sizeof(m));
            scat(m, vname, sizeof(m));
            scat(m, " size=", sizeof(m));
            u2dec(vsize, num);
            scat(m, num, sizeof(m));
            scat(m, vhex ? " hex=1" : " hex=0", sizeof(m));
            scat(m, " lines=", sizeof(m));
            u2dec((unsigned)nvlines, num);
            scat(m, num, sizeof(m));
            scat(m, " win=", sizeof(m));
            u2dec(vwin_len, num);
            scat(m, num, sizeof(m));
            scat(m, " maxy=", sizeof(m));
            u2dec((unsigned)view_max_scroll(), num);
            scat(m, num, sizeof(m));
            scat(m, " textw=", sizeof(m));
            u2dec((unsigned)view_text_w(), num);
            scat(m, num, sizeof(m));
            scat(m, "\n", sizeof(m));
            LOG(m);
        }
#endif
    }

    void view_file(int idx) {
        Fs &fs = cur().fs;
        if (idx < 0 || idx >= fs.count) return;
        scpy(vname, fs.items[idx].name, MAX_NAME);
        fs.path_of(vname, vfull, MAX_PATH);
        vsize = fs.items[idx].size;
        touch_active = false;
        touch_moved = false;
        sb_drag = false;
        mode = MODE_VIEW;
        view_load();
    }

    /* ---------------- messages ---------------- */
    void show_msg(const char *title, const char *detail, const char *hint, int timeout_ms) {
        scpy(msg_title, title, sizeof(msg_title));
        scpy(msg_detail, detail ? detail : "", sizeof(msg_detail));
        scpy(msg_hint, hint ? hint : "", sizeof(msg_hint));
        msg_timeout_ms = timeout_ms;
        back_mode = (mode == MODE_INPUT || mode == MODE_MSG) ? MODE_LIST : mode;
        mode = MODE_MSG;
        draw_msg();
    }

    void show_msg(const char *title, const char *hint, int timeout_ms) {
        show_msg(title, 0, hint, timeout_ms);
    }

    void draw_msg() { draw_dialog(msg_title, msg_detail, msg_hint); }

    /* Blocking message: draws and waits for a key/tap or timeout (port of flash()). */
    void flash(const char *title, const char *hint, int timeout_ms) {
        show_msg(title, hint, timeout_ms);
        int waited = 0;
        while (waited < timeout_ms) {
            unsigned k = in.wait_key(20);
            if (k == DK_ON) {
                quit_req = true;
                break;
            }
            if (k_is_esc(k) || k_is_enter(k)) {
                in.wait_release();
                break;
            }
            if (in.consume_touch()) break;
            waited += 20;
        }
        mode = back_mode;
        redraw();
    }

    /* y/n confirmation (port of confirm()); `detail` adds an optional middle line. */
    bool confirm(const char *title, const char *detail = 0) {
        show_msg(title, detail, UI_CONFIRM_HINT, 0);
        for (;;) {
            unsigned k = in.wait_key(100);
            if (!k) {
                in.consume_touch();
                continue;
            }
            in.wait_release();
            if (k == DK_ON) {
                quit_req = true;
                mode = back_mode;
                redraw();
                return false;
            }
            if (k_is_letter(k, 'y') || k_is_enter(k)) {
                mode = back_mode;
                redraw();
                return true;
            }
            if (k_is_letter(k, 'n') || k_is_esc(k)) {
                mode = back_mode;
                redraw();
                return false;
            }
        }
    }

    /* ---------------- text input ---------------- */
    void draw_input() {
        int bw = 300, bh = 2 + 2 * text_h + 8;
        int bx = (SCREEN_W - bw) / 2;
        int by = (SCREEN_H - bh) / 2;
        fill_rect(bx, by, bw, bh, COL_DLGB);
        fill_rect(bx + 2, by + 2, bw - 4, bh - 4, COL_DLG);
        txt_fit(bx + 6, by + 3, in_prompt, bw - 12, COL_TX);
        /* the editing line with a caret */
        char shown[MAX_NAME + 4];
        scpy(shown, in_text, sizeof(shown));
        /* scroll the visible part so the caret stays visible */
        int w = text_width(shown) + HALF_ADV;
        while (w > bw - 16 && shown[0]) {
            int n = slen(shown);
            for (int i = 0; i < n; ++i) shown[i] = shown[i + 1];
            w = text_width(shown) + HALF_ADV;
        }
        fill_rect(bx + 4, by + 3 + text_h, bw - 8, text_h, COL_DLG);
        txt(bx + 6, by + 3 + text_h, shown, COL_TX);
        int cx = bx + 6 + text_width(shown);
        fill_rect(cx, by + 3 + text_h + 9, 5, 1, COL_TX); /* caret */
    }

    /* Modal one line text input.  Returns true on Enter. */
    bool ask_text(const char *prompt, const char *initial, char *out, int cap) {
        scpy(in_prompt, prompt, sizeof(in_prompt));
        scpy(in_text, initial ? initial : "", sizeof(in_text));
        in_len = slen(in_text);
        back_mode = MODE_LIST;
        mode = MODE_INPUT;
        draw_input();
        for (;;) {
            unsigned k = in.wait_key(100);
            if (!k) {
                in.consume_touch();
                continue;
            }
            in.wait_release();
            if (k_is_enter(k)) {
                scpy(out, in_text, cap);
                mode = MODE_LIST;
                redraw();
                return true;
            }
            if (k == DK_ON) {
                quit_req = true;
                mode = MODE_LIST;
                redraw();
                return false;
            }
            if (k_is_esc(k)) {
                mode = MODE_LIST;
                redraw();
                return false;
            }
            if (k_is_bs(k) || k == 0x8) {
                if (in_len > 0) in_text[--in_len] = 0;
                draw_input();
                continue;
            }
            char ch = 0;
            if (k >= KL_FIRST_PRINT && k <= KL_LAST_PRINT) {
                /* the letter keys report their lowercase ASCII value (a=14 .. y=42) */
                ch = (char)k;
                if (ch >= 'A' && ch <= 'Z') ch = lower(ch);
            } else if (k == DK_SPACE) {
                ch = ' ';
            }
            if (ch && in_len < MAX_NAME - 2) {
                in_text[in_len++] = ch;
                in_text[in_len] = 0;
                draw_input();
            }
        }
    }

    /* ---------------- actions ---------------- */
    /* The current directory of each pane is tracked by the app (Fs::chdir).  _wgetcurdir()
     * is not consulted on purpose: on this firmware it returned "C:\\" after a successful
     * _wchdir() and scribbled over the path buffer.  Every syscall gets an absolute path,
     * so the two panes never depend on the firmware's single working directory. */
    void refresh_pane(Panel &p) {
        p.fs.list_dir(p.fs.cwd);
        clamp_sel(p);
    }

    void refresh() { refresh_pane(cur()); }

    /* After anything that changes the disk both panes are re-read: the other side may show
     * the same directory, and the recursive helpers re-use the active pane's entry array. */
    void refresh_all() {
        refresh_pane(pane[0]);
        refresh_pane(pane[1]);
    }

    /* Put the cursor of `p` on `name` if it is listed (case-insensitive, like FAT). */
    void select_name(Panel &p, const char *name) {
        int i = find_ci(p, name);
        if (i >= 0) {
            p.sel = i;
            clamp_sel(p);
        }
    }

    static int find_ci(Panel &p, const char *name) {
        for (int i = 0; i < p.fs.count; ++i)
            if (!Fs::strcasecmp(p.fs.items[i].name, name)) return i;
        return -1;
    }

    /* Go up one level and land on the directory we came from (as MT does). */
    void go_up() {
        Panel &p = cur();
        char came_from[MAX_NAME];
        came_from[0] = 0;
        int n = slen(p.fs.cwd);
        while (n > 0 && p.fs.cwd[n - 1] == '\\') --n;
        if (n == 0 || p.fs.cwd[n - 1] == ':') return; /* already at the drive root */
        int s = n;
        while (s > 0 && p.fs.cwd[s - 1] != '\\') --s;
        if (n > s) {
            int k = 0;
            for (int i = s; i < n && k < MAX_NAME - 1; ++i) came_from[k++] = p.fs.cwd[i];
            came_from[k] = 0;
        }
        if (!p.fs.chdir("..")) return;
        p.sel = 0;
        p.scroll_y = 0;
        refresh();
        if (came_from[0]) select_name(p, came_from);
    }

    void do_cd(const char *target) {
        Panel &p = cur();
        char t[MAX_PATH];
        scpy(t, target, MAX_PATH);
        /* strip quotes like the Python version */
        for (int i = 0; t[i]; ++i)
            if (t[i] == '"' || t[i] == '\'') t[i] = ' ';
        if (t[0] && t[1] == ':' && !t[2]) {
            /* "C:" -- switch the active drive through the filesystem itself */
            t[0] = upper(t[0]);
            t[2] = '\\';
            t[3] = 0;
        }
        if (p.fs.chdir(t)) {
            p.sel = 0;
            p.scroll_y = 0;
            refresh();
        } else {
            flash(UI_CANNOT_ENTER, t, 1500);
        }
    }

    void open_sel() {
        Panel &p = cur();
        if (p.sel >= p.fs.count) {
            LOG("  open: nothing selected\n");
            return;
        }
        Entry &it = p.fs.items[p.sel];
        if (it.is_dir) {
            LOG("  open: dir\n");
            if (p.fs.chdir(it.name)) {
                p.sel = 0;
                p.scroll_y = 0;
                refresh();
                LOG("  open: chdir ok\n");
            } else {
                LOG("  open: chdir failed\n");
                flash(UI_CANNOT_ENTER, it.name, 1500);
            }
        } else {
            LOG("  open: file\n");
            view_file(p.sel);
        }
    }

    /* Show the active pane's directory in the other pane too. */
    void sync_other() {
        Panel &o = oth();
        if (o.fs.chdir(cur().fs.cwd)) {
            o.sel = cur().sel;
            o.scroll_y = cur().scroll_y;
            refresh_pane(o);
        }
    }

    void do_delete() {
        Panel &p = cur();
        if (p.sel >= p.fs.count) return;
        char name[MAX_NAME];
        scpy(name, p.fs.items[p.sel].name, MAX_NAME);
        char title[160];
        scpy(title, UI_DELETE_Q_PRE, sizeof(title));
        scat(title, name, sizeof(title));
        scat(title, UI_DELETE_Q_POST, sizeof(title));
        if (!confirm(title)) return;
        char full[MAX_PATH];
        p.fs.path_of(name, full, MAX_PATH);
        /* paint the "working" dialog before starting, like the Python version */
        show_msg(UI_DELETING, name, 0);
        bool ok = p.fs.remove_recursive(full, 0);
        mode = MODE_LIST;
        refresh_all();
        if (!ok) flash(UI_DELETE_FAIL, name, 2000);
    }

    void do_mkdir() {
        Panel &p = cur();
        char name[MAX_NAME];
        if (!ask_text(UI_MKDIR_PROMPT, "", name, MAX_NAME)) return;
        while (*name && name[slen(name) - 1] == ' ') name[slen(name) - 1] = 0;
        if (!*name) return;
        char full[MAX_PATH];
        p.fs.path_of(name, full, MAX_PATH);
        if (p.fs.mkdir(full)) {
            refresh_all();
            select_name(p, name);
        } else {
            flash(UI_MKDIR_FAIL, name, 2000);
        }
    }

    void do_rename() {
        Panel &p = cur();
        if (p.sel >= p.fs.count) return;
        char name[MAX_NAME];
        scpy(name, p.fs.items[p.sel].name, MAX_NAME);
        char newname[MAX_NAME];
        if (!ask_text(UI_RENAME_PROMPT, name, newname, MAX_NAME)) return;
        if (!*newname || !strcmp(newname, name)) return;
        char a[MAX_PATH], b[MAX_PATH];
        p.fs.path_of(name, a, MAX_PATH);
        p.fs.path_of(newname, b, MAX_PATH);
        if (p.fs.rename(a, b)) {
            refresh_all();
            select_name(p, newname);
        } else {
            flash(UI_RENAME_FAIL, newname, 2000);
        }
    }

    /* Is `path` equal to `dir` or somewhere below it?  (case-insensitive, FAT names) */
    static bool path_within(const char *path, const char *dir) {
        int n = slen(dir);
        while (n > 0 && dir[n - 1] == '\\') --n;
        for (int i = 0; i < n; ++i)
            if (lower(path[i]) != lower(dir[i])) return false;
        return path[n] == 0 || path[n] == '\\';
    }

    /* Copy (move = false) or move the active selection into the other pane's directory:
     * the dual pane workflow, no separate "paste" mode needed. */
    void do_transfer(bool move) {
        Panel &a = cur();
        Panel &b = oth();
        if (a.sel >= a.fs.count) return;
        char name[MAX_NAME];
        scpy(name, a.fs.items[a.sel].name, MAX_NAME);
        bool is_dir = a.fs.items[a.sel].is_dir;
        char src[MAX_PATH], dst[MAX_PATH];
        a.fs.path_of(name, src, MAX_PATH);
        b.fs.path_of(name, dst, MAX_PATH);

        if (!Fs::strcasecmp(a.fs.cwd, b.fs.cwd)) {
            flash(UI_COPY_SAME, name, 2000);
            return;
        }
        if (is_dir && path_within(b.fs.cwd, src)) {
            flash(UI_TARGET_INSIDE, name, 2000);
            return;
        }

        char title[160];
        scpy(title, move ? UI_MOVE_Q_PRE : UI_COPY_Q_PRE, sizeof(title));
        scat(title, name, sizeof(title));
        scat(title, UI_XFER_Q_POST, sizeof(title));
        char detail[MAX_PATH + 16];
        scpy(detail, UI_XFER_TO, sizeof(detail));
        scat(detail, b.fs.cwd, sizeof(detail));
        if (!confirm(title, detail)) return;
        if (find_ci(b, name) >= 0) {
            char q[160];
            scpy(q, UI_OVERWRITE_Q_PRE, sizeof(q));
            scat(q, name, sizeof(q));
            scat(q, UI_OVERWRITE_Q_POST, sizeof(q));
            if (!confirm(q)) return;
        }

        show_msg(move ? UI_MOVING : UI_COPYING, detail, name, 0);
        bool ok;
        if (move) {
            /* same drive: a rename is instant; otherwise copy, then delete the source */
            ok = a.fs.rename(src, dst);
            if (!ok) {
                ok = is_dir ? a.fs.copy_recursive(src, dst, 0) : a.fs.copy_file(src, dst);
                if (ok) ok = a.fs.remove_recursive(src, 0);
            }
        } else {
            ok = is_dir ? a.fs.copy_recursive(src, dst, 0) : a.fs.copy_file(src, dst);
        }
        mode = MODE_LIST;
        refresh_all();
        if (ok) {
            select_name(b, name);
            char t[160];
            scpy(t, move ? UI_MOVED : UI_COPIED, sizeof(t));
            scat(t, name, sizeof(t));
            flash(t, b.fs.cwd, 1200);
        } else {
            flash(move ? UI_MOVE_FAIL : UI_COPY_FAIL, name, 2000);
        }
    }

    void switch_pane(int p) {
        if (p != active) active = p;
    }

    /* ---------------- key dispatch ---------------- */
    bool on_key_list(unsigned k, bool *quit) {
        if (k == DK_ON) {
            LOG("  act: quit (On)\n");
            *quit = true;
            return true;
        }
        if (help_mode) {
            help_mode = false; /* any key closes the help page */
            return true;
        }
        Panel &p = cur();
        if (k_is_up(k)) {
            LOG("  act: sel-\n");
            --p.sel;
            clamp_sel(p);
            return true;
        }
        if (k_is_down(k)) {
            LOG("  act: sel+\n");
            ++p.sel;
            clamp_sel(p);
            return true;
        }
        if (k_is_left(k)) {
            LOG("  act: pane L\n");
            switch_pane(0);
            return true;
        }
        if (k_is_right(k)) {
            LOG("  act: pane R\n");
            switch_pane(1);
            return true;
        }
        if (k_is_enter(k) || k_is_letter(k, 'v')) {
            LOG("  act: open\n");
            open_sel();
            return true;
        }
        if (k_is_letter(k, 'u') || k_is_esc(k)) {
            LOG("  act: up\n");
            go_up();
            return true;
        }
        if (k_is_letter(k, 'q')) {
            LOG("  act: quit?\n");
            if (confirm(UI_QUIT_Q)) {
                LOG("  act: quit yes\n");
                *quit = true;
            } else {
                LOG("  act: quit no\n");
            }
            return true;
        }
        if (k_is_letter(k, 'i')) {
            if (p.sel < p.fs.count) {
                info_idx = p.sel;
                mode = MODE_INFO;
            }
            return true;
        }
        if (k_is_bs(k) || k_is_letter(k, 'x')) {
            LOG("  act: delete\n");
            do_delete();
            return true;
        }
        if (k_is_letter(k, 'c')) {
            do_transfer(false);
            return true;
        }
        if (k_is_letter(k, 'o')) {
            do_transfer(true);
            return true;
        }
        if (k_is_letter(k, 's')) {
            sync_other();
            return true;
        }
        if (k_is_letter(k, 'm')) {
            do_mkdir();
            return true;
        }
        if (k_is_letter(k, 'r')) {
            refresh_all();
            return true;
        }
        if (k_is_letter(k, 'h') || k == DK_HELP) {
            help_mode = true;
            return true;
        }
        if (k_is_letter(k, 'y')) {
            do_rename();
            return true;
        }
        return false;
    }

    bool on_key_view(unsigned k, bool *quit) {
        if (k == DK_ON) {
            *quit = true;
            return true;
        }
        if (k_is_up(k)) {
            vscroll_y -= VIEW_LINE_H;
            view_clamp();
            return true;
        }
        if (k_is_down(k)) {
            vscroll_y += VIEW_LINE_H;
            view_clamp();
            return true;
        }
        if (k_is_left(k)) {
            if (vhex) {
                if (vwin_off > 0) {
                    unsigned int prev = vwin_off > VIEW_HEX_CHUNK ? vwin_off - VIEW_HEX_CHUNK : 0;
                    view_load_hex_at(prev);
                    vscroll_y = 0;
                    view_clamp();
                }
            } else {
                vxoff -= 32;
                view_clamp();
            }
            return true;
        }
        if (k_is_right(k)) {
            if (vhex) {
                if (vwin_off + vwin_len < vsize) {
                    view_load_hex_at(vwin_off + vwin_len);
                    vscroll_y = 0;
                    view_clamp();
                }
            } else {
                vxoff += 32;
                view_clamp();
            }
            return true;
        }
        if (k_is_enter(k) || k == DK_SPACE) {
            vscroll_y += view_body_h();
            view_clamp();
            return true;
        }
        if (k_is_esc(k) || k_is_bs(k)) {
            mode = MODE_LIST;
            touch_active = false;
            touch_moved = false;
            sb_drag = false;
            return true;
        }
        return false;
    }

    bool on_key_info(unsigned k, bool *quit) {
        if (k == DK_ON) {
            *quit = true;
            return true;
        }
        if (k_is_esc(k) || k_is_enter(k) || k_is_left(k) || k_is_bs(k)) {
            mode = MODE_LIST;
            return true;
        }
        return false;
    }

    bool on_key_menu(unsigned k, bool *quit) {
        if (k == DK_ON) {
            *quit = true;
            return true;
        }
        if (k_is_up(k)) {
            int old = menu_sel;
            --menu_sel;
            if (menu_sel < 0) menu_sel = menu_count() - 1;
            draw_menu_item(old);
            draw_menu_item(menu_sel);
            return false; /* the two rows are repainted in place, no full menu flash */
        }
        if (k_is_down(k)) {
            int old = menu_sel;
            ++menu_sel;
            if (menu_sel >= menu_count()) menu_sel = 0;
            draw_menu_item(old);
            draw_menu_item(menu_sel);
            return false;
        }
        if (k_is_enter(k)) {
            menu_activate(menu_sel);
            return true;
        }
        if (k_is_esc(k) || k_is_bs(k)) {
            mode = MODE_LIST;
            return true;
        }
        return false;
    }

    /* ---------------- touch ---------------- */
    int pane_at_x(int x) const { return (x >= PANE_W + PANE_GAP / 2) ? 1 : 0; }

    /* Row under a screen y, or -1 outside the list viewport. */
    int row_at(int p, int y) const {
        if (y < list_top || y >= list_view_bottom) return -1;
        int i = (pane[p].scroll_y + (y - list_top)) / row_h;
        if (i < 0 || i >= pane[p].fs.count) return -1;
        return i;
    }

    void open_menu(int idx) {
        if (idx < 0 || idx >= cur().fs.count) return;
        cur().sel = idx;
        clamp_sel(cur());
        menu_kind = 0;
        scpy(menu_name, cur().fs.items[idx].name, sizeof(menu_name));
        menu_target = idx;
        menu_sel = 0;
        menu_w = 200;
        menu_h = (1 + MENU_COUNT) * row_h + 6;
        menu_x = (SCREEN_W - menu_w) / 2;
        menu_y = (SCREEN_H - menu_h) / 2;
        touch_active = false;
        touch_hold_ms = 0;
        draw_list(); /* show the selected row under the menu */
        mode = MODE_MENU;
    }

    void open_header_menu() {
        menu_kind = 1;
        menu_target = -1;
        menu_sel = 0;
        scpy(menu_name, UI_MENU_HEADER, sizeof(menu_name));
        menu_w = 200;
        menu_h = (1 + HEADER_MENU_COUNT) * row_h + 6;
        menu_x = (SCREEN_W - menu_w) / 2;
        menu_y = (SCREEN_H - menu_h) / 2;
        touch_active = false;
        touch_hold_ms = 0;
        draw_list();
        mode = MODE_MENU;
    }

    /* -2 = tap outside the box, -1 = title bar/inside but not an item. */
    int menu_hit(int x, int y) const {
        if (x < menu_x || x >= menu_x + menu_w || y < menu_y || y >= menu_y + menu_h) return -2;
        int rel = y - (menu_y + row_h + 2);
        if (rel < 0) return -1;
        int i = rel / row_h;
        return (i >= 0 && i < menu_count()) ? i : -1;
    }

    void menu_activate(int item) {
        int kind = menu_kind;
        mode = MODE_LIST;
        if (kind == 1) {
            switch (item) {
            case 0:
                sync_other();
                break;
            case 1:
                info_idx = (cur().sel >= 0 && cur().sel < cur().fs.count) ? cur().sel : -1;
                mode = MODE_INFO;
                break;
            case 2:
                apply_theme(!g_night);
                break;
            case 3:
                mode = MODE_ABOUT;
                break;
            default:
                break;
            }
            return;
        }
        int idx = menu_target;
        if (idx < 0 || idx >= cur().fs.count) return;
        cur().sel = idx;
        clamp_sel(cur());
        switch (item) {
        case 0: open_sel(); break;
        case 1: do_transfer(false); break;
        case 2: do_transfer(true); break;
        case 3: do_rename(); break;
        case 4: do_delete(); break;
        case 5:
            info_idx = idx;
            mode = MODE_INFO;
            break;
        default: break;
        }
    }

    /* Touch handling: tap selects (a tap on the selected row opens it), dragging
     * scrolls the pane by pixels, and holding still opens the context menu. */
    bool handle_touch(int x, int y, bool down, bool moved, bool up) {
        if (down && !moved && touch_suppress_up) {
            /* The release after the long press was lost; a new touch means the menu is
             * now being operated normally. */
            touch_suppress_up = false;
            touch_active = false;
        }
        if (up && touch_suppress_up) {
            touch_suppress_up = false;
            touch_active = false;
            return true;
        }
        if (mode == MODE_MENU) {
            if (up) {
                int item = menu_hit(x, y);
                if (item >= 0) {
                    menu_activate(item);
                    return true;
                }
                if (item == -2) {
                    mode = MODE_LIST;
                    return true;
                }
            }
            return false;
        }
        if (help_mode) {
            if (up) {
                help_mode = false;
                return true;
            }
            return false;
        }
        if (mode == MODE_ABOUT) {
            if (up) {
                mode = MODE_LIST;
                return true;
            }
            return false;
        }
        if (mode == MODE_INFO) {
            if (up) {
                mode = MODE_LIST;
                return true;
            }
            return false;
        }
        if (mode == MODE_VIEW) {
            /* The whole preview is a pixel scroller: dragging anywhere (except the
             * scrollbar) moves vertically, and horizontally for code.  Hex rows are
             * generated from the loaded bytes, so they scroll the same way.  The
             * scrollbar at the right edge is a separate grab target. */
            if (down) {
                if (!touch_active) {
                    touch_active = true;
                    touch_start_x = x;
                    touch_start_y = y;
                    touch_last_x = x;
                    touch_last_y = y;
                    touch_moved = false;
                    sb_drag = (x >= SCREEN_W - VIEW_SCROLL_W - 4 && y >= list_top);
#ifdef FM_KEY_DEBUG
                    {
                        char m[112], num[16];
                        scpy(m, "view down x=", sizeof(m));
                        u2dec((unsigned)x, num);
                        scat(m, num, sizeof(m));
                        scat(m, " y=", sizeof(m));
                        u2dec((unsigned)y, num);
                        scat(m, num, sizeof(m));
                        scat(m, sb_drag ? " sb=1" : " sb=0", sizeof(m));
                        scat(m, "\n", sizeof(m));
                        LOG(m);
                    }
#endif
                    if (sb_drag) {
                        int th, ty;
                        view_thumb(&th, &ty);
                        if (y >= ty && y < ty + th) {
                            sb_grab = y - ty;
                        } else {
                            sb_grab = th / 2;
                            view_scroll_thumb(y, sb_grab);
                            return true;
                        }
                    }
                    return false;
                }
                if (sb_drag) {
                    view_scroll_thumb(y, sb_grab);
                    return true;
                }
                int dx = x - touch_last_x;
                int dy = y - touch_last_y;
                int adx = x - touch_start_x;
                int ady = y - touch_start_y;
                if (adx < 0) adx = -adx;
                if (ady < 0) ady = -ady;
                int before_y = vscroll_y, before_x = vxoff;
                if (!touch_moved) {
                    if (adx > 2 || ady > 2) {
                        touch_moved = true;
                        vscroll_y -= (y - touch_start_y);
                        if (!vhex) vxoff -= (x - touch_start_x);
#ifdef FM_KEY_DEBUG
                        char m[112], num[16];
                        scpy(m, "view drag start vscroll=", sizeof(m));
                        u2dec((unsigned)(vscroll_y < 0 ? 0 : vscroll_y), num);
                        scat(m, num, sizeof(m));
                        scat(m, " vxoff=", sizeof(m));
                        u2dec((unsigned)(vxoff < 0 ? 0 : vxoff), num);
                        scat(m, num, sizeof(m));
                        scat(m, "\n", sizeof(m));
                        LOG(m);
#endif
                    }
                } else {
                    vscroll_y -= dy;
                    if (!vhex) vxoff -= dx;
                }
                touch_last_x = x;
                touch_last_y = y;
                if (touch_moved) {
                    view_clamp();
                    if (vscroll_y != before_y || vxoff != before_x) return true;
                }
                return false;
            }
            if (up) {
#ifdef FM_KEY_DEBUG
                {
                    char m[128], num[16];
                    scpy(m, "view up vscroll=", sizeof(m));
                    u2dec((unsigned)(vscroll_y < 0 ? 0 : vscroll_y), num);
                    scat(m, num, sizeof(m));
                    scat(m, " vxoff=", sizeof(m));
                    u2dec((unsigned)(vxoff < 0 ? 0 : vxoff), num);
                    scat(m, num, sizeof(m));
                    scat(m, touch_moved ? " moved=1" : " moved=0", sizeof(m));
                    scat(m, "\n", sizeof(m));
                    LOG(m);
                }
#endif
                touch_active = false;
                touch_moved = false;
                sb_drag = false;
                return false;
            }
            return false;
        }
        if (mode != MODE_LIST) return false;

        if (down) {
            if (!touch_active) {
                touch_active = true;
                touch_start_x = x;
                touch_start_y = y;
                touch_last_y = y;
                touch_moved = false;
                touch_long_fired = false;
                touch_hold_ms = 0;
                touch_pane = pane_at_x(x);
                touch_in_header = (y < header_h);
                touch_in_list = (y >= list_top && y < list_view_bottom);
                touch_idx = row_at(touch_pane, y);
                touch_was_active = (touch_pane == active);
                touch_was_selected =
                    (touch_idx >= 0 && touch_was_active && touch_idx == pane[touch_pane].sel);
                if (!touch_was_active) {
                    switch_pane(touch_pane);
                    return true;
                }
                return false;
            }
            int dx = x - touch_start_x;
            int dy = y - touch_start_y;
            if (dx < 0) dx = -dx;
            if (dy < 0) dy = -dy;
            if (!touch_moved && (dx > 6 || dy > 6)) {
                touch_moved = true;
                if (touch_in_list) {
                    int before = pane[touch_pane].scroll_y;
                    scroll_pane(pane[touch_pane], -(y - touch_start_y));
                    touch_last_y = y;
                    return pane[touch_pane].scroll_y != before;
                }
                touch_last_y = y;
                return false;
            }
            if (touch_moved) {
                int d = y - touch_last_y;
                touch_last_y = y;
                if (d && touch_in_list) {
                    int before = pane[touch_pane].scroll_y;
                    scroll_pane(pane[touch_pane], -d);
                    return pane[touch_pane].scroll_y != before;
                }
            }
            return false;
        }

        if (up) {
            if (touch_active) {
                bool tap = !touch_moved && !touch_long_fired;
                int p = touch_pane;
                int idx = touch_idx;
                bool was_act = touch_was_active;
                bool was_sel = touch_was_selected;
                touch_active = false;
                touch_moved = false;
                touch_hold_ms = 0;
                if (tap && idx >= 0) {
                    if (was_sel && was_act) {
                        open_sel();
                    } else {
                        pane[p].sel = idx;
                        clamp_sel(pane[p]);
                    }
                    return true;
                }
                return false;
            }
            /* The down sample may have been coalesced with the up one. */
            if (!moved) {
                int p = pane_at_x(x);
                int idx = row_at(p, y);
                bool was_act = (p == active);
                bool was_sel = (idx >= 0 && was_act && idx == pane[p].sel);
                if (!was_act) {
                    switch_pane(p);
                    if (idx >= 0) {
                        pane[p].sel = idx;
                        clamp_sel(pane[p]);
                    }
                    return true;
                }
                if (idx >= 0) {
                    if (was_sel) open_sel();
                    else {
                        pane[p].sel = idx;
                        clamp_sel(pane[p]);
                    }
                    return true;
                }
            }
        }
        return false;
    }

    /* ---------------- main loop ---------------- */
    /* Quit like the doom/nofrendo examples do: leave the main loop, end the worker
     * threads, and let main() return.  No infinite loop, no LCD power calls. */
    void shutdown() {
        LOG("shutdown\n");
        if (in.thread) OSTerminateThread(in.thread, 0);
        LOG("shutdown: thread ended\n");
    }

    void run() {
        boot_step(1);
        LOG("picking starting directory\n");
        pane[0].fs.get_cwd();
        scpy(pane[1].fs.cwd, pane[0].fs.cwd, MAX_PATH);
        BOOT_SAY("fm: cwd\n");
        boot_step(2);
        LOG("first list_dir\n");
        refresh_all();
        BOOT_SAY("fm: listed\n");
        boot_step(3);
        mode = MODE_LIST;
        LOG("first redraw\n");
        redraw();
        LOG("first redraw returned\n");
        BOOT_SAY("fm: drawn\n");
        boot_step(4);
        LOG("wait_release\n");
        in.wait_release();
        LOG("creating event thread\n");
        in.start();
        BOOT_SAY("fm: input thread\n");
        boot_step(5);
        for (;;) {
            unsigned k = in.wait_key(16);
            bool acted = false;
            bool quit = false;
            if (k) {
                g_last_key = k;
#ifdef FM_KEY_DEBUG
                {
                    char m[48];
                    scpy(m, "key code 0x", sizeof(m));
                    char hx[4];
                    u2hex(k, 2, hx);
                    scat(m, hx, sizeof(m));
                    scat(m, " km=", sizeof(m));
                    u2hex(DK_ESC, 2, hx);
                    scat(m, hx, sizeof(m));
                    if (k_is_esc(k)) scat(m, " (esc)", sizeof(m));
                    else if (k_is_letter(k, 'y')) scat(m, " (y)", sizeof(m));
                    else if (k_is_letter(k, 'n')) scat(m, " (n)", sizeof(m));
                    else if (k_is_enter(k)) scat(m, " (enter)", sizeof(m));
                    scat(m, "\n", sizeof(m));
                    LOG(m);
                }
#endif
                /* No wait_release() here: the input layer handles repeat and the key
                 * release resets the state, so holding a key scrolls continuously. */
                if (mode == MODE_LIST) acted = on_key_list(k, &quit);
                else if (mode == MODE_VIEW) acted = on_key_view(k, &quit);
                else if (mode == MODE_INFO) acted = on_key_info(k, &quit);
                else if (mode == MODE_MENU) acted = on_key_menu(k, &quit);
                else if (mode == MODE_ABOUT) acted = on_key_about(k, &quit);
            }
            int tx, ty;
            bool tdown, tmoved, tup;
            Mode before_touch = mode;
            while (in.take_touch(&tx, &ty, &tdown, &tmoved, &tup))
                acted = handle_touch(tx, ty, tdown, tmoved, tup) || acted;
            /* A tap may have opened a viewer/dialog; do not let the rest of a fast
             * double-tap (queued by the event thread) immediately close it again. */
            if (mode != before_touch) in.consume_touch();

            /* No touch event means the finger is resting still: count towards long press. */
            if (mode == MODE_LIST && touch_active && !touch_moved && !touch_long_fired) {
                touch_hold_ms += 16;
                if (touch_hold_ms >= 500) {
                    touch_long_fired = true;
                    if (touch_in_header) {
                        open_header_menu();
                        touch_suppress_up = true;
                        acted = true;
                    } else if (touch_in_list && touch_idx >= 0) {
                        open_menu(touch_idx);
                        touch_suppress_up = true;
                        acted = true;
                    }
                }
            }

            if (quit || quit_req) {
                shutdown();
                return;
            }
            if (acted) redraw();
        }
    }
};


/* ============================================================================
 * 9. Entry point
 * ============================================================================ */
static Browser g_browser;


int main() {
    /* Keep the app alive: the SDK's own samples all disable the idle power-off.
     * 85 == SYSVAR_SYSPWCTRL, 2 == SET, 1 == TRUE. */
    LOG("fm build: viewer v2, direct framebuffer + windowed scroller\n");
    LOG("fm.elf boot: main entered\n");
    SetSystemVariable(85, 2, 1);
    LOG("SetSystemVariable ok\n");
    fb_init();
    boot_step(0);
    g_browser.run();
    /* Returning from main is how the SDK's doom/nofrendo ports leave the app. */
    LOG("main: returned from run, exiting\n");
    return 0;
}
