// Project Cereb -- Configuration Mode CAN checks (dashboard and USB serial; docs/roadmap.md,
// CAN bus support). Both block the caller for a few seconds at most and return JSON.
//
// runCanSelfTestJson(): the board alone. Self-test mode sends frames that need no ACK and
// receives them back through the transceiver, which checks the TWAI controller, both pins and
// the transceiver with nothing on J6. The frames do go out on the bus, so run it with nothing
// connected or on an idle bus. Their IDs (standard 0x7FF, extended 0x1FFFFFFx) are ones no
// target arm uses.
//
// runCanListenJson(): listen-only at every supported bit rate in turn, never driving the bus (not
// even an ACK), so it is safe on a live bus. It reports the IDs heard at each rate, so it finds
// devices that transmit on their own (AgileX PiPER streams its joint feedback); motors that only
// answer commands (DaMiao, RobStride) stay silent and need the active scan of a later phase.
#pragma once

#include <Arduino.h>

// {"ok":bool,"bitrate":N,"sent":N,"received":N,"mismatched":N,"ms":N,"error":"..."(when !ok),
//  "stats":{state,tx_failed,bus_errors,bus_off_count,tx_error_counter,rx_error_counter}}
String runCanSelfTestJson(uint32_t bitrate);

// {"rates":[{"bitrate":N,"frames":N,"bus_errors":N,"ids":[{"id":N,"extended":bool,"count":N}...]}...],
//  "detected_bitrate":N or null,"ms":N}
String runCanListenJson();
