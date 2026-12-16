// SPDX-License-Identifier: Apache-2.0
// What each pin of the pic32cm1216mc00032 can do; written by tools/pins.py from the names in the chip's header
static const struct pin pins[CRAFT_PINS] = {
    [ 0] = { 1,  0, NONE      , { MUX(3, 1, 0), NONE }, { MUX(4, 2, 0), NONE } },     // PA0
    [ 1] = { 1,  1, NONE      , { MUX(3, 1, 1), NONE }, { MUX(4, 2, 1), NONE } },     // PA1
    [ 2] = { 1,  2, AIN(0,  0), { NONE, NONE }, { NONE, NONE } },     // PA2
    [ 3] = { 1,  3, AIN(0,  1), { NONE, NONE }, { NONE, NONE } },     // PA3
    [ 4] = { 1,  4, AIN(0,  4), { MUX(3, 0, 0), NONE }, { MUX(4, 0, 0), NONE } },     // PA4
    [ 5] = { 1,  5, AIN(0,  5), { MUX(3, 0, 1), NONE }, { MUX(4, 0, 1), NONE } },     // PA5
    [ 6] = { 1,  6, AIN(0,  6), { MUX(3, 0, 2), NONE }, { MUX(4, 1, 0), NONE } },     // PA6
    [ 7] = { 1,  7, AIN(0,  7), { MUX(3, 0, 3), NONE }, { MUX(4, 1, 1), NONE } },     // PA7
    [ 8] = { 1, -1, AIN(0,  8), { MUX(2, 0, 0), MUX(3, 2, 0) }, { MUX(4, 0, 0), MUX(5, 1, 2) } },     // PA8
    [ 9] = { 1,  9, AIN(0,  9), { MUX(2, 0, 1), MUX(3, 2, 1) }, { MUX(4, 0, 1), MUX(5, 1, 3) } },     // PA9
    [10] = { 1, 10, AIN(0, 10), { MUX(2, 0, 2), MUX(3, 2, 2) }, { MUX(4, 1, 0), MUX(5, 0, 2) } },     // PA10
    [11] = { 1, 11, AIN(0, 11), { MUX(2, 0, 3), MUX(3, 2, 3) }, { MUX(4, 1, 1), MUX(5, 0, 3) } },     // PA11
    [14] = { 1, 14, NONE      , { MUX(2, 2, 2), NONE }, { MUX(5, 0, 4), NONE } },     // PA14
    [15] = { 1, 15, NONE      , { MUX(2, 2, 3), NONE }, { MUX(5, 0, 5), NONE } },     // PA15
    [16] = { 1,  0, NONE      , { MUX(2, 1, 0), MUX(3, 3, 0) }, { MUX(4, 2, 0), MUX(5, 0, 6) } },     // PA16
    [17] = { 1,  1, NONE      , { MUX(2, 1, 1), MUX(3, 3, 1) }, { MUX(4, 2, 1), MUX(5, 0, 7) } },     // PA17
    [18] = { 1,  2, NONE      , { MUX(2, 1, 2), MUX(3, 3, 2) }, { MUX(5, 0, 2), NONE } },     // PA18
    [19] = { 1,  3, NONE      , { MUX(2, 1, 3), MUX(3, 3, 3) }, { MUX(5, 0, 3), NONE } },     // PA19
    [22] = { 1,  6, NONE      , { MUX(2, 3, 0), NONE }, { MUX(5, 0, 4), NONE } },     // PA22
    [23] = { 1,  7, NONE      , { MUX(2, 3, 1), NONE }, { MUX(5, 0, 5), NONE } },     // PA23
    [24] = { 1, 12, NONE      , { MUX(2, 3, 2), NONE }, { MUX(5, 1, 2), NONE } },     // PA24
    [25] = { 1, 13, NONE      , { MUX(2, 3, 3), NONE }, { MUX(5, 1, 3), NONE } },     // PA25
    [27] = { 1, 15, NONE      , { NONE, NONE }, { NONE, NONE } },     // PA27
    [28] = { 1,  8, NONE      , { NONE, NONE }, { NONE, NONE } },     // PA28
    [30] = { 1, 10, NONE      , { MUX(3, 1, 2), NONE }, { MUX(4, 1, 0), NONE } },     // PA30
    [31] = { 1, 11, NONE      , { MUX(3, 1, 3), NONE }, { MUX(4, 1, 1), NONE } },     // PA31
};
