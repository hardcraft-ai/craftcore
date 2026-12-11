// SPDX-License-Identifier: Apache-2.0
// The console in the browser, served by the device itself on port 80, and a WebSocket at /ws that is one more link
// of the line protocol (as untrusted as the TCP socket).
#pragma once

void web_start(void);   // once the station has an address
void web_poll(void);    // from the main loop
