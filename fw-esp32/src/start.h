// SPDX-License-Identifier: Apache-2.0
#pragma once

void start_read(void);              // once, at the start: the cause, and the log's entry of it
void start_say(void);               // ++last
void start_hang(const char *how);   // ++hang; "fault": in a fault. Does not come back
