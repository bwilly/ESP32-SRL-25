// MqttPing.cpp
#include "MqttPing.h"

#include <WiFi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "lwip/ip_addr.h"
#include "ping/ping_sock.h"

namespace
{
    // A mutex (not portMUX) because the guarded struct holds Strings that may allocate.
    SemaphoreHandle_t s_lock = nullptr;
    HostPingResult s_result;     // guarded by s_lock
    uint32_t s_sumMs = 0;        // accumulated RTT for avg, ping task only
    SemaphoreHandle_t s_endSem = nullptr;

    struct Lock
    {
        Lock() { xSemaphoreTake(s_lock, portMAX_DELAY); }
        ~Lock() { xSemaphoreGive(s_lock); }
    };

    struct Job
    {
        String host;
        uint16_t port;
        uint32_t count;
    };

    void onPingSuccess(esp_ping_handle_t hdl, void *)
    {
        uint32_t elapsed = 0;
        esp_ping_get_profile(hdl, ESP_PING_PROF_TIMEGAP, &elapsed, sizeof(elapsed));

        {
            Lock lk;
            if (s_result.received == 0 || elapsed < s_result.minMs)
                s_result.minMs = elapsed;
            if (elapsed > s_result.maxMs)
                s_result.maxMs = elapsed;
            s_result.received++;
            s_sumMs += elapsed;
            s_result.avgMs = s_sumMs / s_result.received;
        }
    }

    void onPingTimeout(esp_ping_handle_t, void *) {}

    void onPingEnd(esp_ping_handle_t hdl, void *)
    {
        uint32_t transmitted = 0;
        esp_ping_get_profile(hdl, ESP_PING_PROF_REQUEST, &transmitted, sizeof(transmitted));

        {
            Lock lk;
            s_result.transmitted = transmitted;
        }

        xSemaphoreGive(s_endSem);
    }

    void finishWithError(const String &err)
    {
        {
            Lock lk;
            s_result.error = err;
            s_result.state = HostPingResult::Error;
            s_result.finishedAtMs = millis();
        }
    }

    void pingTask(void *arg)
    {
        Job *job = static_cast<Job *>(arg);

        IPAddress ip;
        if (WiFi.status() != WL_CONNECTED)
        {
            finishWithError("WiFi not connected");
        }
        else if (!WiFi.hostByName(job->host.c_str(), ip))
        {
            finishWithError("DNS lookup failed for " + job->host);
        }
        else
        {
            {
                Lock lk;
                s_result.resolvedIp = ip.toString();
            }

            // ---- ICMP echo ----
            esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();
            IP_ADDR4(&cfg.target_addr, ip[0], ip[1], ip[2], ip[3]);
            cfg.count = job->count;
            cfg.interval_ms = 500;
            cfg.timeout_ms = 1000;

            esp_ping_callbacks_t cbs = {};
            cbs.on_ping_success = onPingSuccess;
            cbs.on_ping_timeout = onPingTimeout;
            cbs.on_ping_end = onPingEnd;

            esp_ping_handle_t hdl = nullptr;
            if (esp_ping_new_session(&cfg, &cbs, &hdl) == ESP_OK)
            {
                esp_ping_start(hdl);
                // count * (interval + timeout) upper bound, plus slack
                xSemaphoreTake(s_endSem, pdMS_TO_TICKS(job->count * 1500 + 3000));
                esp_ping_stop(hdl);
                esp_ping_delete_session(hdl);
            }

            // ---- TCP connect to broker port (ICMP may be filtered; this is what MQTT actually needs) ----
            if (job->port != 0)
            {
                WiFiClient client;
                unsigned long t0 = millis();
                bool ok = client.connect(ip, job->port, 3000);
                unsigned long dt = millis() - t0;
                client.stop();

                {
                    Lock lk;
                    s_result.tcpChecked = true;
                    s_result.tcpOk = ok;
                    s_result.tcpMs = dt;
                }
            }

            {
                Lock lk;
                s_result.state = HostPingResult::Done;
                s_result.finishedAtMs = millis();
            }
        }

        delete job;
        vTaskDelete(nullptr);
    }
}

static void ensureInit()
{
    // Called from the async_tcp task only; first call happens before any ping task exists.
    if (!s_lock)
        s_lock = xSemaphoreCreateMutex();
    if (!s_endSem)
        s_endSem = xSemaphoreCreateBinary();
}

bool hostPingStart(const String &host, uint16_t port, uint32_t count)
{
    ensureInit();

    {
        Lock lk;
        if (s_result.state == HostPingResult::Running)
            return false;
        s_result = HostPingResult();
        s_result.state = HostPingResult::Running;
        s_result.host = host;
        s_result.port = port;
        s_sumMs = 0;
    }

    xSemaphoreTake(s_endSem, 0); // clear any stale give

    Job *job = new Job{host, port, count};
    if (xTaskCreate(pingTask, "hostPing", 4096, job, 1, nullptr) != pdPASS)
    {
        delete job;
        finishWithError("Failed to create ping task");
        return false;
    }
    return true;
}

HostPingResult hostPingSnapshot()
{
    ensureInit();
    Lock lk;
    return s_result;
}
