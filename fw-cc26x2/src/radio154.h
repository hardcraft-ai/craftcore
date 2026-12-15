// SPDX-License-Identifier: Apache-2.0
// The CC26x2's IEEE 802.15.4 radio (radio154.c); ++radio itself is common/ieee154.c's
#pragma once

void radio154_poll(void);               // hands received frames on
void radio154_off(void);                // the radio without power, as after a reset
