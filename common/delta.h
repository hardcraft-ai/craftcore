// SPDX-License-Identifier: Apache-2.0
// A new program told as its difference from the one that runs: what ++fw delta receives, and console/delta.js makes.
//
// The program that runs stays as it is while the new one is written elsewhere, so a piece of it can be copied from
// anywhere at any time. The stream is a series of steps until the new program is whole. Numbers are seven bits a
// byte, lowest first, the top bit set on all but the last:
//
//   literals    how many bytes follow as they are, and those bytes
//   length      how many bytes to copy from the old program
//   from        where from, as the distance from where the last copy ended plus this step's literals;
//               zigzag: 0, -1, 1, -2, 2 ... are 0, 1, 2, 3, 4
//   corrections over the copy, until its length is full: how many bytes are right, how many after them are not,
//               and those bytes as they should be
//
// Code that has moved is the same but for the addresses in it, a byte or two every now and then: a correction costs
// two bytes more than what it corrects, and a program built again after a change is a few per cent of its size.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t size, old_size;                                // of the new program and the old: set these four,
    bool (*read)(uint32_t at, uint8_t *to, size_t n);       // from the old program      the rest zero
    bool (*write)(const uint8_t *data, size_t n);           // the new program's next bytes
    uint32_t out;                                           // bytes of the new program so far
    uint32_t number, left, run, from;
    uint8_t shift, state;
    bool held;
} craft_delta_t;

// Takes the stream's next bytes and returns how many of them it is done with, or -1 when the stream is not one for
// these programs or a read or write failed. It stops after writing `room` bytes, so that one call never takes long
// however much a step copies: what was not taken is given again, at the start of the next call.
int craft_delta_take(craft_delta_t *d, const uint8_t *in, size_t n, uint32_t room);
