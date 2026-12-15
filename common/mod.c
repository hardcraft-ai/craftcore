// SPDX-License-Identifier: Apache-2.0
// The module loader (mod.h). A module file (tools/mod/craftmod.py makes it) is a header, the image linked to address 0,
// the places in the image that hold an address, and the names of the functions it calls with the place for each. The
// file is received straight to where the module will run; loading adds the base to the addresses, fills in the
// functions, and clears the module's variables over what is then no longer needed.
#include "mod.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SLOTS 16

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
} slot_t;

static slot_t slots[SLOTS];
static uint8_t *arena;
static size_t arena_size;
static const craft_sym_t *own;

// What is being received
static struct {
    uint8_t *at;
    size_t size, got;
    header_t h;
    char args[128];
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

// Where a function is; *from is the slot that exports it, -1 for the program's own
static void *symbol(const char *name, int *from) {
    void *fn = lookup(kernel, name);
    *from = -1;
    if (!fn) fn = lookup(own, name);
    for (int i = 0; !fn && i < SLOTS; i++)
        if (slots[i].m && (fn = lookup(slots[i].m->exports, name))) *from = i;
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

static uint32_t crc32(uint32_t c, const uint8_t *p, size_t n) {
    while (n--) {
        c ^= *p++;
        for (int i = 0; i < 8; i++) c = c >> 1 ^ (0xedb88320u & -(c & 1));
    }
    return c;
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

// The whole file is in: make it a module and start it
static void load(void) {
    const header_t *h = &in.h;
    uint8_t *base = in.at;
    size_t tail = in.size - sizeof *h;
    uint32_t crc = crc32(crc32(0xffffffffu, (const uint8_t *)h, offsetof(header_t, crc)), base, tail);
    if (~crc != h->crc) { fail("the file arrived damaged", NULL); return; }

    int slot = -1;
    for (int i = SLOTS - 1; i >= 0; i--) if (!slots[i].m) slot = i;
    if (slot < 0) { fail("no slot free: ++rmmod one first", NULL); return; }

    const uint16_t *rel = (const uint16_t *)(base + h->image);
    for (uint32_t i = 0; i < h->relocs; i++) {
        if (rel[i] >= h->image / 4) { fail("not a module: an address outside it", NULL); return; }
        ((uint32_t *)base)[rel[i]] += (uint32_t)(uintptr_t)base;
    }
    uint32_t uses = 0;
    const uint8_t *p = base + h->image + ((h->relocs * 2 + 3) & ~3u), *end = p + h->imports;
    while (p < end) {
        uint32_t place;
        int from;
        memcpy(&place, p, 4);
        const char *name = (const char *)p + 4;
        size_t n = strnlen(name, (size_t)(end - p) - 4);
        if (p + 4 + n >= end || place % 4 || place >= h->image) { fail("not a module: a name outside it", NULL); return; }
        void *fn = symbol(name, &from);
        if (!fn) { fail("unknown symbol", name); return; }
        if (from >= 0) uses |= 1u << from;
        ((uint32_t *)base)[place / 4] = (uint32_t)(uintptr_t)fn;
        p += 4 + ((n + 4) & ~(size_t)3);
    }
    memset(base + h->image, 0, h->bss);
    __asm volatile("dsb\n isb" ::: "memory");

    const craft_module_t *m = (const craft_module_t *)(base + h->module);
    if (find(m->name) >= 0) { fail("already loaded:", m->name); return; }
    for (const craft_sym_t *s = m->exports; s && s->name; s++) {
        int from;
        if (symbol(s->name, &from)) { fail("somebody exports already", s->name); return; }
    }
    slots[slot] = (slot_t){ m, base, round8(h->image + h->bss), uses };
    craft_hal_owner = (uint8_t)(slot + 1);
    int r = m->init ? m->init(in.args) : 0;
    craft_hal_owner = 0;
    char b[96];
    if (r) {
        craft_hal_release((uint8_t)(slot + 1));
        slots[slot].m = NULL;
        snprintf(b, sizeof b, "its start gave %d", r);
        fail(b, NULL);
        return;
    }
    snprintf(b, sizeof b, "loaded %s %s at %08lx, %u bytes\n", m->name, m->version, (unsigned long)(uintptr_t)base,
             (unsigned)slots[slot].size);
    craft_reply(b);
    in.size = 0;
}

static int hex(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    c |= 0x20;
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

// ++insmod SIZE [args], then ++insmod +HEX… until SIZE bytes are in; each line is answered with how many there are
static void insmod(const char *a) {
    char b[48];
    if (!craft_trusted()) { craft_reply("error: modules are loaded over USB or a cable only\n"); return; }
    if (a && *a == '+') {
        if (!in.size) { craft_reply("error: ++insmod SIZE first\n"); return; }
        for (a++; *a; a += 2) {
            int hi = hex(a[0]), lo = hi < 0 ? -1 : hex(a[1]);
            if (lo < 0 || in.got >= in.size) { fail("bad data, start again", NULL); return; }
            size_t i = in.got++;
            if (i < sizeof in.h) ((uint8_t *)&in.h)[i] = (uint8_t)(hi << 4 | lo);
            else in.at[i - sizeof in.h] = (uint8_t)(hi << 4 | lo);
            if (in.got == sizeof in.h) {
                const header_t *h = &in.h;
                size_t tail = in.size - sizeof in.h, max = arena_size;
                if (h->magic != 0x444f4d43u) { fail("not a module", NULL); return; }
                if (h->abi != CRAFT_MOD_ABI) { fail("made for another version of craftcore", NULL); return; }
                if (!arch_ok(h)) { fail("made for another kind of processor", NULL); return; }
                if (h->image > max || h->bss > max || h->relocs > max || h->imports > max || h->image % 4 || h->module % 4
                    || h->image + ((h->relocs * 2 + 3) & ~3u) + h->imports != tail
                    || h->module + sizeof(craft_module_t) > h->image) { fail("not a module", NULL); return; }
                size_t need = h->image + h->bss;
                in.at = room(round8(need > tail ? need : tail));
                if (!in.at) { fail("no room for it: ++lsmod", NULL); return; }
            }
        }
        if (in.got == in.size) { load(); return; }
        craft_reply_int((int)in.got);
        return;
    }
    size_t n = a ? strtoul(a, NULL, 10) : 0;
    const char *args = a ? strchr(a, ' ') : NULL;
    in.size = 0;
    if (n <= sizeof in.h || n > arena_size + sizeof in.h) {
        snprintf(b, sizeof b, "error: SIZE is %u..%u\n", (unsigned)sizeof in.h + 1, (unsigned)(arena_size + sizeof in.h));
        craft_reply(b);
        return;
    }
    if (args && strlen(args + 1) >= sizeof in.args) { craft_reply("error: too long arguments\n"); return; }
    strcpy(in.args, args ? args + 1 : "");
    in.size = n;
    in.got = 0;
    craft_reply_int(0);
}

static void rmmod(const char *name) {
    char b[96];
    if (!craft_trusted()) { craft_reply("error: modules are taken out over USB or a cable only\n"); return; }
    int i = name ? find(name) : -1, user;
    if (i < 0) snprintf(b, sizeof b, "error: not loaded: %.40s\n", name ? name : "");
    else if (!slots[i].at) snprintf(b, sizeof b, "error: %.40s is compiled in\n", name);
    else if ((user = used_by(i)) >= 0) snprintf(b, sizeof b, "error: %.32s is in use by %.32s\n", name, slots[user].m->name);
    else {
        craft_hal_owner = (uint8_t)(i + 1);
        if (slots[i].m->exit) slots[i].m->exit();
        craft_hal_owner = 0;
        craft_hal_release((uint8_t)(i + 1));         // the pins, buses and interrupts it left behind
        slots[i].m = NULL;
        in.size = 0;            // a file half received may have been placed around it
        snprintf(b, sizeof b, "removed %.40s\n", name);
    }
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
        slots[i] = (slot_t){ *builtin, NULL, 0, 0 };
        craft_hal_owner = (uint8_t)(i + 1);
        if ((*builtin)->init && (*builtin)->init("")) {
            craft_hal_release((uint8_t)(i + 1));
            slots[i].m = NULL;
        }
        craft_hal_owner = 0;
    }
}
