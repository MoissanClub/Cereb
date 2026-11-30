// Project Cereb -- "Scan bus" (dashboard, Configuration Mode): finds which servos are on the
// motor bus by pinging every ID at the usual baud rates, in both protocol families.
//
// Only PING and READ instructions are sent, never a write, so nothing moves and no torque turns
// on. Feetech STS/SCS speak the same packet format as Dynamixel Protocol 1.0, so the Feetech
// sweep also finds Protocol 1.0 Dynamixels; their model number is read from the Feetech address
// and will not match a known name.
#pragma once

#include <Arduino.h>

#include <cstddef>
#include <cstdint>

struct BusScanServo {
  const char *protocol;  // "FEETECH" or "DYNAMIXEL_P2"
  uint32_t baud_rate;
  uint8_t id;
  uint16_t model;        // model number (0 if the read failed)
  uint16_t voltage_dv;   // present input voltage in 0.1 V (0 if the read failed)
};

// Runs the whole scan (about 4 s; the caller blocks) and returns it as JSON:
// {"found":[{protocol,baud_rate,id,model,model_name,voltage}...],"scanned":[{protocol,baud_rate}...],
//  "ms":N,"suggested":{"device_type","baud_rate"} or null}
String runBusScanJson();
