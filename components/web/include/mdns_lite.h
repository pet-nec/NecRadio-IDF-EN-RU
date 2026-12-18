#pragma once

/* necradio.local -> the radio's address (mDNS A record only). Starts a small task that
 * waits for Wi-Fi by itself; call once after the network stack is up. */
void mdns_lite_start(void);
