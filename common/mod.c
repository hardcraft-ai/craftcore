// SPDX-License-Identifier: Apache-2.0
// The module loader (mod.h). A module file (tools/mod/craftmod.py makes it) is a header, the image linked to address 0,
// the places in the image that hold an address, and the names of the functions it calls with the place for each. The
// file is received straight to where the module will run; loading adds the base to the addresses, fills in the
// functions, and clears the module's variables over what is then no longer needed.
#include "mod.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "store.h"

#define SLOTS 16
#if CRAFT_STORE
#define STORING in.store
#else                       // without a store the compiler leaves out what is about it
#define STORING false
#define craft_store_size() 0u
#endif

typedef struct {
    uint32_t magic;         // "CMOD"
    uint16_t abi;
    uint8_t arch, hardfp;   // Tag_CPU_arch of Arm's build attributes; floats in FPU registers in calls
    uint32_t image, bss;    // bytes
    uint32_t relocs;        // how many, 16 bits each: the place in the image, in words
    uint32_t imports;       // bytes: for each the place (32 bits) and the name, filled with zeros to whole words
    uint32_t module;        // the place of craft_module
    uint32_t crc;           // CRC-32 of the header before this and of all that follows it
} header_t;

typedef struct {
    const craft_module_t *m;    // NULL: free
    uint8_t *at;                // NULL: compiled in
    size_t size;
    uint32_t uses;              // bit per slot whose functions it calls
    const char *args;           // what it was started with, after its variables
    uint32_t seq;               // of the stored file it came from (store.h), 0: not from the store
} slot_t;

static slot_t slots[SLOTS];
static uint8_t *arena;
static size_t arena_size;
static const craft_sym_t *own;
static int app = -1;            // the slot ++start filled

// What is being received
static struct {
    uint8_t *at;
    size_t size, got;
    header_t h;
    char args[128];
    char label[16];
    char was[16];               // the version that went before it was loaded
    bool store, app;            // to the store instead of RAM; started by ++start
    uint32_t seq;
} in;

bool craft_arg(const char *args, const char *key, char *out, size_t n) {
    size_t k = strlen(key);
    for (const char *p = args; p && *p; ) {
        while (*p == ' ') p++;
        size_t len = strcspn(p, " ");
        if (len > k && p[k] == '=' && !strncmp(p, key, k)) {
            size_t v = len - k - 1;
            if (v >= n) return false;
            memcpy(out, p + k + 1, v);
            out[v] = 0;
            return true;
        }
        p += len;
    }
    return false;
}

int craft_arg_pin(const char *args, const char *key) {
    char name[8];
    return craft_arg(args, key, name, sizeof name) ? craft_pin(name) : -1;
}

bool craft_arg_power(const char *args) {
    char name[8];
    int pin = craft_arg_pin(args, "pwr");
    if (!craft_arg(args, "pwr", name, sizeof name)) return true;
    if (!craft_pin_take(pin)) return false;
    craft_pin_write(pin, true);
    craft_pin_mode(pin, CRAFT_PIN_OUT);
    craft_wait_us(50000);
    return true;
}

int craft_arg_i2c(const char *args, uint32_t hz) {
    return craft_arg_power(args) ? craft_i2c_open(craft_arg_pin(args, "sda"), craft_arg_pin(args, "scl"), hz) : -1;
}

// craftcore's functions and the part of the C library that modules share with the program
static const craft_sym_t kernel[] = {
    CRAFT_SYM(craft_out), CRAFT_SYM(craft_reply), CRAFT_SYM(craft_reply_int), CRAFT_SYM(craft_trusted),
    CRAFT_SYM(craft_link), CRAFT_SYM(craft_send), CRAFT_SYM(craft_led), CRAFT_SYM(craft_led_state),
    CRAFT_SYM(craft_ms), CRAFT_SYM(craft_is_cmd), CRAFT_SYM(craft_arg),
    CRAFT_SYM(craft_pin), CRAFT_SYM(craft_pin_take), CRAFT_SYM(craft_pin_give), CRAFT_SYM(craft_pin_mode),
    CRAFT_SYM(craft_pin_write), CRAFT_SYM(craft_pin_read), CRAFT_SYM(craft_pin_watch), CRAFT_SYM(craft_wait_us),
    CRAFT_SYM(craft_i2c_open), CRAFT_SYM(craft_i2c_close), CRAFT_SYM(craft_i2c),
    CRAFT_SYM(craft_spi_open), CRAFT_SYM(craft_spi_close), CRAFT_SYM(craft_spi), CRAFT_SYM(craft_arg_pin),
    CRAFT_SYM(craft_arg_power), CRAFT_SYM(craft_arg_i2c),
    CRAFT_SYM(craft_us), CRAFT_SYM(craft_timer), CRAFT_SYM(craft_timer_stop), CRAFT_SYM(craft_adc), CRAFT_SYM(craft_pwm),
    CRAFT_SYM(craft_uart_open), CRAFT_SYM(craft_uart_close), CRAFT_SYM(craft_uart_write), CRAFT_SYM(craft_uart_read),
    CRAFT_SYM(memcpy), CRAFT_SYM(memmove), CRAFT_SYM(memset), CRAFT_SYM(memcmp), CRAFT_SYM(strlen), CRAFT_SYM(strcmp),
    CRAFT_SYM(strncmp), CRAFT_SYM(strchr), CRAFT_SYM(strcpy), CRAFT_SYM(strncpy), CRAFT_SYM(strcat),
    CRAFT_SYM(strtol), CRAFT_SYM(strtoul), CRAFT_SYM(atoi), CRAFT_SYM(snprintf),
    {0}
};

static void *lookup(const craft_sym_t *t, const char *name) {
    for (; t && t->name; t++) if (!strcmp(t->name, name)) return t->fn;
    return NULL;
}

// Where a function is; *from is the slot that exports it, -1 for the program's own. The slot `but` is passed over: its
// module is being replaced.
static void *symbol(const char *name, int *from, int but) {
    void *fn = lookup(kernel, name);
    *from = -1;
    if (!fn) fn = lookup(own, name);
    for (int i = 0; !fn && i < SLOTS; i++)
        if (i != but && slots[i].m && (fn = lookup(slots[i].m->exports, name))) *from = i;
    return fn;
}

static int find(const char *name) {
    for (int i = 0; i < SLOTS; i++) if (slots[i].m && !strcmp(slots[i].m->name, name)) return i;
    return -1;
}

static int used_by(int slot) {
    for (int i = 0; i < SLOTS; i++) if (slots[i].m && (slots[i].uses >> slot & 1)) return i;
    return -1;
}

// The first gap of n bytes: from the start, or after one of the modules
static uint8_t *room(size_t n) {
    for (int i = -1; i < SLOTS; i++) {
        if (i >= 0 && (!slots[i].m || !slots[i].at)) continue;
        uint8_t *p = i < 0 ? arena : slots[i].at + slots[i].size;
        bool ok = p <= arena + arena_size && n <= (size_t)(arena + arena_size - p);
        for (int k = 0; ok && k < SLOTS; k++)
            if (slots[k].m && slots[k].at && p < slots[k].at + slots[k].size && slots[k].at < p + n) ok = false;
        if (ok) return p;
    }
    return NULL;
}

static bool arch_ok(const header_t *h) {
#if defined(__ARM_PCS_VFP)
    if (!h->hardfp) return false;
#else
    if (h->hardfp) return false;
#endif
    switch (h->arch) {
    case 11: case 12: return true;                                  // v6-M runs on all of them
#if __ARM_ARCH >= 7
    case 10: return true;                                           // v7-M
#endif
#if defined(__ARM_FEATURE_DSP) && __ARM_ARCH >= 7
    case 13: return true;                                           // v7E-M
#endif
#if __ARM_ARCH >= 8
    case 16: return true;                                           // v8-M baseline
#if defined(__ARM_ARCH_8M_MAIN__)
    case 17: return true;                                           // v8-M mainline
#endif
#endif
    default: return false;
    }
}

static size_t round8(size_t n) { return (n + 7) & ~(size_t)7; }

static void fail(const char *why, const char *what) {
    char b[160];
    snprintf(b, sizeof b, "error: %s%s%s\n", why, what ? " " : "", what ? what : "");
    craft_reply(b);
    in.size = 0;
}

// What is wrong with a file's header, or NULL; tail: how long the rest of the file is
static const char *header_fault(const header_t *h, size_t tail) {
    size_t max = arena_size;
    if (h->magic != 0x444f4d43u) return "not a module";
    if (h->abi != CRAFT_MOD_ABI) return "made for another version of craftcore";
    if (!arch_ok(h)) return "made for another kind of processor";
    if (h->image > max || h->bss > max || h->relocs > max || h->imports > max || h->image % 4 || h->module % 4
        || h->image + ((h->relocs * 2 + 3) & ~3u) + h->imports != tail
        || h->module + sizeof(craft_module_t) > h->image) return "not a module";
    return NULL;
}

static bool whole(const header_t *h, const uint8_t *tail, size_t n) {
    return ~craft_crc32(craft_crc32(0xffffffffu, h, offsetof(header_t, crc)), tail, n) == h->crc;
}

// The functions it calls, looked up; with image, filled into it. What is wrong, or NULL; *what: the name it is about
static const char *imports(const header_t *h, const uint8_t *tail, uint8_t *image, uint32_t *uses, int but, const char **what) {
    const uint8_t *p = tail + h->image + ((h->relocs * 2 + 3) & ~3u), *end = p + h->imports;
    *uses = 0;
    *what = NULL;
    while (p < end) {
        uint32_t place;
        int from;
        memcpy(&place, p, 4);
        const char *name = (const char *)p + 4;
        size_t n = strnlen(name, (size_t)(end - p) - 4);
        if (p + 4 + n >= end || place % 4 || place >= h->image) return "not a module: a name outside it";
        void *fn = symbol(name, &from, but);
        if (!fn) { *what = name; return "unknown symbol"; }
        if (from >= 0) *uses |= 1u << from;
        if (image) ((uint32_t *)image)[place / 4] = (uint32_t)(uintptr_t)fn;
        p += 4 + ((n + 4) & ~(size_t)3);
    }
    return NULL;
}

// A string in a file's image before its addresses are filled in: field 0 of craft_module_t is the name, 1 the version
static const char *text(const header_t *h, const uint8_t *tail, int field, size_t max) {
    uint32_t at;
    memcpy(&at, tail + h->module + (size_t)field * 4, 4);
    if (at >= h->image) return NULL;
    size_t n = strnlen((const char *)tail + at, h->image - at);
    return n && n < h->image - at && n < max ? (const char *)tail + at : NULL;
}

static void out(int i) {
    craft_hal_owner = (uint8_t)(i + 1);
    if (slots[i].m->exit) slots[i].m->exit();
    craft_hal_owner = 0;
    craft_hal_release((uint8_t)(i + 1));         // the pins, buses and interrupts it left behind
    slots[i].m = NULL;
    if (app == i) app = -1;
}

// Why the module in slot i cannot go now, said, or false
static bool held(int i) {
    char b[96];
    int user = used_by(i);
    if (slots[i].at && user < 0) return false;
    if (!slots[i].at) snprintf(b, sizeof b, "%.40s is compiled in", slots[i].m->name);
    else snprintf(b, sizeof b, "%.32s is in use by %.32s%s", slots[i].m->name, slots[user].m->name, user == app ? ": ++stop" : "");
    fail(b, NULL);
    return true;
}

// Out with the module that the one in `in` replaces, which gets its arguments when none were given, and is the app if it was
static void replace(int old) {
    if (!in.args[0] && slots[old].args) strcpy(in.args, slots[old].args);
    if (old == app) in.app = true;
    in.was[0] = 0;
    strncat(in.was, slots[old].m->version, sizeof in.was - 1);
    out(old);
}

static size_t need(const header_t *h) {
    size_t tail = h->image + ((h->relocs * 2 + 3) & ~3u) + h->imports, run = h->image + h->bss + sizeof in.args;
    return round8(run > tail ? run : tail);
}

// The whole file is in: make it a module and start it. One of the same name goes before it.
static void load(void) {
    const header_t *h = &in.h;
    uint8_t *base = in.at;
    const char *why, *what;
    uint32_t uses;
    if (!whole(h, base, in.size - sizeof *h)) { fail("the file arrived damaged", NULL); return; }

    const char *name = text(h, base, 0, 24);
    if (!name || !text(h, base, 1, 16)) { fail("not a module: no name or version", NULL); return; }
    int old = find(name), slot = old;
    for (int i = SLOTS - 1; i >= 0 && old < 0; i--) if (!slots[i].m) slot = i;
    if (slot < 0) { fail("no slot free: ++rmmod one first", NULL); return; }
    if (old >= 0 && held(old)) return;

    const uint16_t *rel = (const uint16_t *)(base + h->image);
    for (uint32_t i = 0; i < h->relocs; i++) {
        if (rel[i] >= h->image / 4) { fail("not a module: an address outside it", NULL); return; }
        ((uint32_t *)base)[rel[i]] += (uint32_t)(uintptr_t)base;
    }
    if ((why = imports(h, base, base, &uses, old, &what))) { fail(why, what); return; }
    memset(base + h->image, 0, h->bss);
    __asm volatile("dsb\n isb" ::: "memory");

    const craft_module_t *m = (const craft_module_t *)(base + h->module);
    for (const craft_sym_t *s = m->exports; s && s->name; s++) {
        int from;
        if (symbol(s->name, &from, old)) { fail("somebody exports already", s->name); return; }
    }
    char b[128];
    if (old >= 0) {
        replace(old);
    }
    char *args = (char *)base + h->image + h->bss;
    strcpy(args, in.args);
    slots[slot] = (slot_t){ m, base, round8(h->image + h->bss + strlen(args) + 1), uses, args, in.seq };
    if (in.app) app = slot;
    craft_hal_owner = (uint8_t)(slot + 1);
    int r = m->init ? m->init(args) : 0;
    craft_hal_owner = 0;
    if (r) {
        craft_hal_release((uint8_t)(slot + 1));
        slots[slot].m = NULL;
        if (app == slot) app = -1;
        snprintf(b, sizeof b, "its start gave %d%s%s%s", r, in.was[0] ? ", and " : "", in.was, in.was[0] ? " is out" : "");
        fail(b, NULL);
        return;
    }
    snprintf(b, sizeof b, "%s %s %s at %08lx, %u bytes%s%s\n", in.app ? "started" : "loaded", m->name, m->version,
             (unsigned long)(uintptr_t)base, (unsigned)slots[slot].size, in.was[0] ? ", instead of " : "", in.was);
    craft_reply(b);
    in.size = 0;
}

// The whole file is in the store: give it its name
static void keep(void) {
    const uint8_t *tail = craft_store_written() + sizeof in.h;
    char b[128];
    if (!whole(&in.h, tail, in.size - sizeof in.h)) { fail("the file arrived damaged", NULL); return; }
    const char *name = text(&in.h, tail, 0, 24), *version = text(&in.h, tail, 1, 16);
    if (!name || !version) { fail("not a module: no name or version", NULL); return; }
    const craft_stored_t *f = craft_store_end(name, version, in.label[0] ? in.label : version);
    if (!f) { fail("the flash did not take it", NULL); return; }
    snprintf(b, sizeof b, "stored %s %s as %s, %u bytes\n", f->name, f->version, f->label, (unsigned)f->size);
    craft_reply(b);
    in.size = 0;
}

static int hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    c |= 0x20;
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

// The next word of a line into buf, "" if it has none or it does not fit; returns what follows it
static const char *word(const char *s, char *buf, size_t n) {
    while (*s == ' ') s++;
    size_t len = strcspn(s, " ");
    buf[0] = 0;
    if (len < n) { memcpy(buf, s, len); buf[len] = 0; }
    s += len;
    while (*s == ' ') s++;
    return s;
}

// +HEX…: the next bytes of the file, to RAM or to the store
static void receive(const char *a) {
    if (!in.size) { craft_reply("error: start with the SIZE\n"); return; }
    for (; *a; a += 2) {
        int hi = hex(a[0]), lo = hi < 0 ? -1 : hex(a[1]);
        if (lo < 0 || in.got >= in.size) { fail("bad data, start again", NULL); return; }
        size_t i = in.got++;
        uint8_t c = (uint8_t)(hi << 4 | lo);
        if (i < sizeof in.h) ((uint8_t *)&in.h)[i] = c;
        else if (!STORING) in.at[i - sizeof in.h] = c;
        if (in.got == sizeof in.h) {
            const char *why = header_fault(&in.h, in.size - sizeof in.h);
            if (why) { fail(why, NULL); return; }
            if (STORING) {
                if (!craft_store_begin(in.size)) { fail("no room in the store: ++delmod", NULL); return; }
            } else if (!(in.at = room(need(&in.h)))) { fail("no room for it: ++lsmod", NULL); return; }
        }
        if (STORING && in.got >= sizeof in.h
            && !(i < sizeof in.h ? craft_store_put((uint8_t *)&in.h, sizeof in.h) : craft_store_put(&c, 1))) {
            fail("the flash did not take it", NULL);
            return;
        }
    }
    if (in.got < in.size) craft_reply_int((int)in.got);
    else if (STORING) keep();
    else load();
}

static void expect(const char *a, size_t limit) {
    char b[48];
    size_t n = a ? strtoul(a, NULL, 10) : 0;
    in.size = 0;
    if (n <= sizeof in.h || n > limit) {
        snprintf(b, sizeof b, "error: SIZE is %u..%u\n", (unsigned)sizeof in.h + 1, (unsigned)limit);
        craft_reply(b);
        return;
    }
    in.size = n;
    in.got = 0;
    in.seq = 0;
    in.app = false;
    in.was[0] = 0;
    craft_reply_int(0);
}

static bool trusted(void) {
    if (craft_trusted()) return true;
    craft_reply("error: modules are changed over USB or a cable only\n");
    return false;
}

static bool take_args(const char *a) {
    if (strlen(a) >= sizeof in.args) { craft_reply("error: too long arguments\n"); return false; }
    strcpy(in.args, a);
    return true;
}

// NAME [VERSION] [key=value …]: one of the stored modules into use. As much as can be is looked at before the one in
// use goes, for RAM seldom holds both.
static void take(const char *a, bool as_app) {
    char name[24], label[16] = "", b[96];
    const char *why, *what;
    uint32_t uses;
    in.size = 0;
    if (!craft_store_size()) { craft_reply("error: no store on this board\n"); return; }
    a = word(a, name, sizeof name);
    if (*a && !memchr(a, '=', strcspn(a, " "))) {
        a = word(a, label, sizeof label);
        if (!label[0]) { craft_reply("error: too long a version\n"); return; }
    }
    const craft_stored_t *f = craft_store_find(name, label[0] ? label : NULL);
    if (!f) {
        snprintf(b, sizeof b, "error: not in the store: %s%s%s\n", name, label[0] ? " " : "", label);
        craft_reply(b);
        return;
    }
    if (!take_args(a)) return;
    const uint8_t *tail = craft_store_file(f) + sizeof in.h;
    memcpy(&in.h, craft_store_file(f), sizeof in.h);
    if ((why = header_fault(&in.h, f->size - sizeof in.h))) { fail(why, NULL); return; }
    if (!whole(&in.h, tail, f->size - sizeof in.h)) { fail("the file in the store is damaged", NULL); return; }
    int old = find(f->name);
    // The app that runs goes for the new one
    if (as_app && app >= 0 && app != old && held(app)) return;
    if (old >= 0 && held(old)) return;
    if ((why = imports(&in.h, tail, NULL, &uses, old, &what))) { fail(why, what); return; }
    if (as_app && app >= 0 && app != old) {
        if (uses >> app & 1) { fail("it uses the app that runs:", slots[app].m->name); return; }
        out(app);
    }
    in.size = f->size;
    in.seq = f->seq;
    in.app = as_app;
    in.was[0] = 0;
    if (old >= 0) replace(old);
    if (!(in.at = room(need(&in.h)))) { fail("no room for it: ++lsmod", NULL); return; }
    memcpy(in.at, tail, f->size - sizeof in.h);
    load();
}

// ++insmod SIZE [args], then ++insmod +HEX… until SIZE bytes are in; each line is answered with how many there are.
// ++insmod NAME [VERSION] [args]: from the store.
static void insmod(const char *a) {
    if (!trusted()) return;
    if (a && *a == '+') {
        if (STORING) in.size = 0;
        receive(a + 1);
    } else if (a && (*a < '0' || *a > '9')) take(a, false);
    else {
        const char *args = a ? strchr(a, ' ') : NULL;
        if (!take_args(args ? args + 1 : "")) return;
        in.store = false;
        expect(a, arena_size + sizeof in.h);
    }
}

// ++loadmod SIZE [LABEL], then ++loadmod +HEX…: to the store only; nothing that runs changes
static void loadmod(const char *a) {
    if (!trusted()) return;
    if (!craft_store_size()) { craft_reply("error: no store on this board\n"); return; }
    if (a && *a == '+') {
        if (!STORING) in.size = 0;
        receive(a + 1);
        return;
    }
    const char *l = a ? strchr(a, ' ') : NULL;
    in.label[0] = 0;
    if (l && (word(l, in.label, sizeof in.label), !in.label[0] || strchr(in.label, '=') || !strcmp(in.label, "latest"))) {
        craft_reply("error: a label is a word of at most 15 characters, without =, and not latest\n");
        return;
    }
    in.store = true;
    expect(a, craft_store_size());
}

static void delmod(const char *a) {
    char name[24], label[16], b[96];
    if (!trusted()) return;
    word(word(a ? a : "", name, sizeof name), label, sizeof label);
    const craft_stored_t *f = label[0] ? craft_store_find(name, label) : NULL;
    if (!label[0]) snprintf(b, sizeof b, "error: ++delmod NAME VERSION\n");
    else if (!f) snprintf(b, sizeof b, "error: not in the store: %s %s\n", name, label);
    else {
        bool ok;
        snprintf(b, sizeof b, "deleted %s %s\n", f->name, f->label);
        ok = craft_store_remove(f);
        in.size = 0;
        if (!ok) snprintf(b, sizeof b, "error: the flash did not take it\n");
    }
    craft_reply(b);
}

static void stored(void) {
    char b[128];
    if (!craft_store_size()) { craft_reply("error: no store on this board\n"); return; }
    for (const craft_stored_t *f = NULL; (f = craft_store_next(f)); ) {
        int i = find(f->name);
        bool own_label = !strcmp(f->label, f->version);
        snprintf(b, sizeof b, "%s %s%s%s%s %u%s\n", f->name, f->label, own_label ? "" : " (", own_label ? "" : f->version,
                 own_label ? "" : ")", (unsigned)f->size, i >= 0 && slots[i].seq == f->seq ? ", in use" : "");
        craft_reply(b);
    }
    snprintf(b, sizeof b, "room for %u of %u bytes\n", (unsigned)craft_store_room(), (unsigned)craft_store_size());
    craft_reply(b);
}

static void rmmod(const char *name) {
    char b[64];
    if (!trusted()) return;
    int i = name ? find(name) : -1;
    if (i < 0) snprintf(b, sizeof b, "error: not loaded: %.40s\n", name ? name : "");
    else {
        if (held(i)) return;
        out(i);
        in.size = 0;            // a file half received may have been placed around it
        snprintf(b, sizeof b, "removed %.40s\n", name);
    }
    craft_reply(b);
}

static void stop(void) {
    char b[64];
    if (!trusted()) return;
    if (app < 0) { craft_reply("no app runs\n"); return; }
    if (held(app)) return;
    snprintf(b, sizeof b, "stopped %.40s\n", slots[app].m->name);
    out(app);
    in.size = 0;
    craft_reply(b);
}

static void lsmod(void) {
    char b[96];
    size_t taken = 0;
    for (int i = 0; i < SLOTS; i++) {
        if (!slots[i].m) continue;
        if (slots[i].at) snprintf(b, sizeof b, "%s %s %u at %08lx", slots[i].m->name, slots[i].m->version,
                                  (unsigned)slots[i].size, (unsigned long)(uintptr_t)slots[i].at);
        else snprintf(b, sizeof b, "%s %s compiled in", slots[i].m->name, slots[i].m->version);
        craft_reply(b);
        if (i == app) craft_reply(", the app");
        for (int k = 0, n = 0; k < SLOTS; k++) {
            if (!slots[k].m || !(slots[k].uses >> i & 1)) continue;
            craft_reply(n++ ? "," : ", used by ");
            craft_reply(slots[k].m->name);
        }
        craft_reply("\n");
        taken += slots[i].at ? slots[i].size : 0;
    }
    snprintf(b, sizeof b, "%u of %u bytes free\n", (unsigned)(arena_size - taken), (unsigned)arena_size);
    craft_reply(b);
}

bool craft_modules_command(const char *line) {
    const char *a;
    if (craft_is_cmd(line, "insmod", &a)) insmod(a);
    else if (craft_is_cmd(line, "rmmod", &a)) rmmod(a);
    else if (craft_is_cmd(line, "loadmod", &a)) loadmod(a);
    else if (craft_is_cmd(line, "delmod", &a)) delmod(a);
    else if (craft_is_cmd(line, "store", &a)) stored();
    else if (craft_is_cmd(line, "start", &a)) {
        if (!a) craft_reply("error: ++start NAME [VERSION] [key=value …]\n");
        else if (trusted()) take(a, true);
    } else if (craft_is_cmd(line, "stop", &a)) stop();
    else if (craft_is_cmd(line, "lsmod", &a)) lsmod();
    else if (craft_is_cmd(line, "modhelp", &a)) {
        for (int i = 0; i < SLOTS; i++) if (slots[i].m && slots[i].m->help) craft_reply(slots[i].m->help);
        craft_reply("++modhelp\n");
    } else {
        bool done = false;
        for (int i = 0; i < SLOTS && !done; i++) {
            if (!slots[i].m || !slots[i].m->command) continue;
            craft_hal_owner = (uint8_t)(i + 1);
            done = slots[i].m->command(line);
        }
        craft_hal_owner = 0;
        return done;
    }
    return true;
}

void craft_modules_poll(void) {
    for (int i = 0; i < SLOTS; i++) {
        if (!slots[i].m || !slots[i].m->poll) continue;
        craft_hal_owner = (uint8_t)(i + 1);
        slots[i].m->poll();
    }
    craft_hal_owner = 0;
}

void craft_modules_init(void *ram, size_t size, const craft_sym_t *symbols, const craft_module_t *const *builtin) {
    arena = ram;
    arena_size = size & ~(size_t)7;
    own = symbols;
    for (int i = 0; builtin && *builtin && i < SLOTS; i++, builtin++) {
        slots[i] = (slot_t){ .m = *builtin };
        craft_hal_owner = (uint8_t)(i + 1);
        if ((*builtin)->init && (*builtin)->init("")) {
            craft_hal_release((uint8_t)(i + 1));
            slots[i].m = NULL;
        }
        craft_hal_owner = 0;
    }
}
