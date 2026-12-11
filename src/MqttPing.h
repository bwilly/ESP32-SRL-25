// MqttPing.h
// Non-blocking reachability check of a host: ICMP echo (ESP-IDF esp_ping) + TCP connect to a port.
// Runs in its own FreeRTOS task so it never blocks the async_tcp web handler.
#pragma once

#include <Arduino.h>

struct HostPingResult
{
    enum State { Idle, Running, Done, Error };

    State state = Idle;
    String host;
    uint16_t port = 0;
    String resolvedIp;
    String error;           // set when state == Error (e.g. DNS failure)

    // ICMP
    uint32_t transmitted = 0;
    uint32_t received = 0;
    uint32_t minMs = 0;
    uint32_t maxMs = 0;
    uint32_t avgMs = 0;

    // TCP connect to host:port
    bool tcpChecked = false;
    bool tcpOk = false;
    uint32_t tcpMs = 0;

    unsigned long finishedAtMs = 0;
};

// Starts a check if none is running. Returns false if one is already in progress.
bool hostPingStart(const String &host, uint16_t port, uint32_t count = 4);

// Thread-safe snapshot of the latest result.
HostPingResult hostPingSnapshot();
