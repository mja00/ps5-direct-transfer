#pragma once

/* Private /30 between eth0 and the PC, which must be 10.55.0.1. */
#define ETHLINK_IF    "eth0"
#define ETHLINK_ADDR  "10.55.0.2"
#define ETHLINK_MASK  "255.255.255.252"
#define ETHLINK_BCAST "10.55.0.3"

/* Whether eth0 is up and has our address. */
int ethlink_ok(void);

/* Bring eth0 up and add our address. Returns 0, or -1 with errno set. */
int ethlink_up(void);
