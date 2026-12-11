#include "WebRoutes.h"

#include <Arduino.h>
#include <WiFi.h>
#include <SPIFFS.h>

// Your project headers / globals
#include "shared_vars.h"
#include "HtmlVarProcessor.h"
// #include "ConfigDump.h"
#include "ConfigLoad.h"
#include "TemperatureReading.h"
#include "TemperatureSensor.h"
#include "MqttPing.h"
// #include "BootstrapConfig.h"

// ---- Externs from elsewhere in your codebase ----

extern String version;

// UI / sensors
extern String printDS18b20(void);
extern String SendHTML(TemperatureReading *readings, int maxReadings);
extern String buildPrometheusMultiTemptExport(TemperatureReading *readings);
extern const char *readAndGeneratePrometheusExport(const char *deviceName);
extern float readDHTTemperature();

// CHT sensor global you referenced (envSensor.read)
extern decltype(envSensor) envSensor;

// W1 / temp sensor globals referenced by routes
extern TemperatureSensor temptSensor;

// Legacy POST handler you’re retiring later (kept for now)
extern void handlePostParameters(AsyncWebServerRequest *request);

// Bootstrapping JSON save function (MUST have external linkage; see notes below)
extern bool saveBootstrapConfigJson(const String &jsonBody, String &err);

// Cache helper
extern bool clearConfigJsonCache(fs::FS &fs);

// OTA scheduling globals
extern String g_otaUrl;
extern bool g_otaRequested;
extern volatile unsigned long g_restartRequestedAt;

// Legacy map still used by /ota/run currently
extern std::map<std::string, std::string *> paramToVariableMap;

// Your “processor” callback
extern String processor(const String &var);

// Bootstrap “defer work out of async_tcp” flags/buffers
extern volatile bool g_bootstrapPending;
extern String g_bootstrapBody;
extern String g_bootstrapErr;

static void registerRoutesIndex(AsyncWebServer &server)
{
    server.on("/routes", HTTP_GET, [](AsyncWebServerRequest *request)
              {

        struct LinkRow {
            const char *name;
            const char *path;
            const char *method;   // "GET" or "POST"
            const char *notes;    // optional
        };

        static const LinkRow rows[] = {
            // ---- Config/common ----
            {"POST bootstrap JSON",                  "/config/post/bootstrap",                  "POST", "raw JSON (curl/Postman). Path: /config/post/bootstrap"},
            {"Show FNAME_BOOTSTRAP",                 "/config/show/FNAME_BOOTSTRAP",            "GET",  ""},
            {"Show FNAME_CONFIG",                    "/config/show/FNAME_CONFIG",               "GET",  ""},
            {"Show EFFECTIVE_CACHE_PATH (legacy)",   "/config/show/EFFECTIVE_CACHE_PATH",       "GET",  ""},
            {"Show FNAME_CONFIGREMOTE",              "/config/show/FNAME_CONFIGREMOTE",         "GET",  ""},

            {"Delete EFFECTIVE_CACHE_PATH (legacy)", "/config/delete/file/EFFECTIVE_CACHE_PATH","GET",  ""},
            {"Delete FNAME_CONFIG",                  "/config/delete/file/FNAME_CONFIG",        "GET",  ""},
            {"Delete FNAME_BOOTSTRAP",               "/config/delete/file/FNAME_BOOTSTRAP",     "GET",  ""},
            {"Delete FNAME_CONFIGREMOTE",            "/config/delete/file/FNAME_CONFIGREMOTE",  "GET",  ""},

            // ---- SPIFFS ----
            {"List SPIFFS files",                    "/spiffs/ls",                              "GET",  "name, size, and used/total bytes"},

            // ---- MQTT ----
            {"Ping MQTT broker",                     "/mqtt/ping",                              "GET",  "ICMP echo + TCP connect to gConfig.mqtt.server:port; shows result page"},

            // ---- Device ----
            {"Device restart",                       "/device/restart",                         "GET",  ""},

            // ---- OTA ----
            {"Run OTA",                              "/ota/run",                                "GET",  ""},

            // ---- Station UI ----
            {"Root page (index)",                    "/",                                       "GET",  "SPIFFS /index.html"},
            {"Root POST (legacy form submit)",       "/",                                       "POST", "calls handlePostParameters + restart"},
            {"Prometheus metrics",                   "/metrics",                                "GET",  ""},
            {"Device name",                          "/devicename",                             "GET",  ""},
            {"BSSID",                                "/bssid",                                  "GET",  ""},
            {"IP address",                           "/ip",                                     "GET",  "station IP (falls back to softAP IP in AP mode)"},
            {"DHT temperature",                      "/temperature",                            "GET",  ""},
            {"CHT temperature",                      "/cht/temperature",                        "GET",  ""},
            {"CHT humidity",                         "/cht/humidity",                           "GET",  ""},
            {"Manage (WiFi manager page)",           "/manage",                                 "GET",  "SPIFFS /wifimanager.html"},
            {"Version",                              "/version",                                "GET",  ""},
            {"OneWire (raw)",                        "/onewire",                                "GET",  ""},
            {"OneWire HTML",                         "/onewiretempt",                           "GET",  ""},
            {"OneWire metrics",                      "/onewiremetrics",                         "GET",  ""},
        };

        String html;
        html.reserve(8192);

        html += "<!doctype html><html><head>"
                "<meta charset='utf-8'/>"
                "<meta name='viewport' content='width=device-width, initial-scale=1'/>"
                "<title>Endpoints</title>"
                "<style>"
                "body{font-family:system-ui,-apple-system,Segoe UI,Roboto,Arial;margin:16px;}"
                "table{border-collapse:collapse;width:100%;}"
                "th,td{border:1px solid #ddd;padding:10px;vertical-align:top;}"
                "th{background:#f5f5f5;text-align:left;}"
                "a{word-break:break-all;}"
                ".method{font-family:ui-monospace,SFMono-Regular,Menlo,Monaco,Consolas,monospace;white-space:nowrap;}"
                ".notes{color:#666;font-size:0.9em;}"
                "textarea{width:100%;min-height:120px;}"
                "button{padding:8px 12px;}"
                "</style>"
                "</head><body>"
                "<h2>Device Endpoints</h2>"
                "<table>"
                "<tr><th>Name</th><th>Method</th><th>Action</th><th>Notes</th></tr>";

        for (auto &r : rows) {
            html += "<tr>";
            html += "<td>"; html += r.name; html += "</td>";
            html += "<td class='method'>"; html += r.method; html += "</td>";

            html += "<td>";
            if (strcmp(r.method, "GET") == 0) {
                html += "<a href='";
                html += r.path;
                html += "'>";
                html += r.path;
                html += "</a>";
            } else {
                // Render a mini form for POST endpoints.
                // NOTE: this posts form-encoded. For raw JSON endpoints, keep using curl/Postman.
                html += "<form method='POST' enctype='text/plain' action='";
                html += r.path;
                html += "'>";
                html += "<textarea name='json' placeholder='Paste JSON or form content here'></textarea><br/>";
                html += "<button type='submit'>POST</button>";
                html += "</form>";
            }
            html += "</td>";

            html += "<td class='notes'>";
            html += (r.notes ? r.notes : "");
            html += "</td>";

            html += "</tr>";
        }

        html += "</table></body></html>";

        request->send(200, "text/html", html); });
}

// -------------------------
// /config/* endpoints
// -------------------------

static void registerConfigRoutesCommon(AsyncWebServer &server)
{

    server.on("/config/post/bootstrap", HTTP_POST, [](AsyncWebServerRequest *request)
              {

    if (request->hasArg("json")) {
        g_bootstrapBody = request->arg("json");
        g_bootstrapPending = true;
        request->send(200, "text/plain", "Bootstrap received");
        return;
    }

    if (request->hasArg("plain")) {
        g_bootstrapBody = request->arg("plain");
        g_bootstrapPending = true;
        request->send(200, "text/plain", "Bootstrap received");
        return;
    }

    if (request->contentLength() == 0) {
        request->send(400, "text/plain", "Missing json field");
    } }, nullptr, [](AsyncWebServerRequest *request, uint8_t *data, size_t len, size_t index, size_t total)
              {
    if (request->hasArg("json") || request->hasArg("plain") || total == 0) {
        return;
    }

    if (index == 0) {
        g_bootstrapBody = "";
        g_bootstrapBody.reserve(total);
    }

    for (size_t i = 0; i < len; ++i) {
        g_bootstrapBody += static_cast<char>(data[i]);
    }

    if (index + len != total) {
        return;
    }

    if (g_bootstrapBody.isEmpty()) {
        request->send(400, "text/plain", "Missing json field");
        return;
    }

    g_bootstrapPending = true;
    request->send(200, "text/plain", "Bootstrap received"); });

    // View the locally stored working config: /config.json
    server.on("/config/show/FNAME_BOOTSTRAP", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        const char *path = FNAME_BOOTSTRAP;
        if (!SPIFFS.exists(path)) {
            request->send(404, "text/plain", "No /bootstrap.json stored");
            return;
        }
        request->send(SPIFFS, path, "application/json"); });

    // View the locally stored working config: /config.json
    server.on("/config/show/FNAME_CONFIG", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        const char *path = FNAME_CONFIG;
        if (!SPIFFS.exists(path)) {
            request->send(404, "text/plain", "No /config.json stored");
            return;
        }
        request->send(SPIFFS, path, "application/json"); });

    // View the effective cache file (NOTE: EFFECTIVE_CACHE_PATH comes from ConfigLoad.h)
    // legacy
    server.on("/config/show/EFFECTIVE_CACHE_PATH", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        const char *path = EFFECTIVE_CACHE_PATH;

        if (!SPIFFS.exists(path)) {
            request->send(404, "text/plain", "No effective cache file stored");
            return;
        }

        request->send(SPIFFS, path, "application/json"); });

    // View the last downloaded remote snapshot: /config-remote.json
    server.on("/config/show/FNAME_CONFIGREMOTE", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        const char *path = FNAME_CONFIGREMOTE;

        if (!SPIFFS.exists(path)) {
            request->send(404, "text/plain", "No /config-remote.json stored");
            return;
        }

        request->send(SPIFFS, path, "application/json"); });

    // Clear cache helper
    // legacy
    server.on("/config/delete/file/EFFECTIVE_CACHE_PATH", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        bool ok = deleteJsonFile(SPIFFS, EFFECTIVE_CACHE_PATH);
        if (ok) {
            request->send(200, "text/plain",
                          "legacy Config JSON cache cleared. It will not be used until remote config repopulates it.");
        } else {
            request->send(500, "text/plain", "Failed to clear config JSON cache.");
        } });

    server.on("/config/delete/file/FNAME_CONFIG", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        bool ok = deleteJsonFile(SPIFFS, FNAME_CONFIG);
        if (ok) {
            request->send(200, "text/plain",
                          "Config.JSON deleted.");
        } else {
            request->send(500, "text/plain", "Failed to clear config JSON.");
        } });

    server.on("/config/delete/file/FNAME_BOOTSTRAP", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        bool ok = deleteJsonFile(SPIFFS, FNAME_BOOTSTRAP);
        if (ok) {
            request->send(200, "text/plain",
                          "Config bootstrap deleted.");
        } else {
            request->send(500, "text/plain", "Failed to clear config JSON.");
        } });

    server.on("/config/delete/file/FNAME_CONFIGREMOTE", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        bool ok = deleteJsonFile(SPIFFS, FNAME_CONFIGREMOTE);
        if (ok) {
            request->send(200, "text/plain",
                          "remote config stored locally has been deleted.");
        } else {
            request->send(500, "text/plain", "Failed to clear config JSON.");
        } });

    // List all files on SPIFFS (flat filesystem, so walking "/" finds everything)
    server.on("/spiffs/ls", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        String out;
        File root = SPIFFS.open("/");
        if (!root || !root.isDirectory()) {
            request->send(500, "text/plain", "Failed to open SPIFFS root");
            return;
        }
        File f = root.openNextFile();
        while (f) {
            out += f.name();
            out += "\t";
            out += String(f.size());
            out += " bytes\n";
            f = root.openNextFile();
        }
        out += "\nused: " + String(SPIFFS.usedBytes()) + " / " + String(SPIFFS.totalBytes()) + " bytes\n";
        request->send(200, "text/plain", out); });
}

// -------------------------
// /device/* endpoints
// -------------------------

static void registerDeviceRoutes(AsyncWebServer &server)
{
    server.on("/device/restart", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        // Don't block or restart inside the async_tcp handler: the response would never
        // flush, the browser sees a reset and retries, and the device restarts again.
        // Schedule it for loop() instead (same pattern as /ota/run).
        logger.log("Restart: requested via /device/restart; scheduling\n");
        g_restartRequestedAt = millis() | 1; // never 0, which means "none"

        // replaceState moves the URL to /routes so a browser refresh won't trigger another restart.
        static const char html[] =
            "<!doctype html><html><head><meta charset='utf-8'/>"
            "<meta name='viewport' content='width=device-width, initial-scale=1'/>"
            "<title>Restarting</title>"
            "<style>body{font-family:system-ui,-apple-system,Segoe UI,Roboto,Arial;margin:16px;}</style>"
            "<script>history.replaceState(null,'','/routes');</script>"
            "</head><body>"
            "<h2>Restart scheduled</h2>"
            "<p>The device will reboot in a couple of seconds and should be back in about 10-20 seconds.</p>"
            "<p><a href='/routes'>Back to endpoints</a> (after it comes back up)</p>"
            "</body></html>";
        AsyncWebServerResponse *response = request->beginResponse(200, "text/html", html);
        response->addHeader("Connection", "close");
        request->send(response); });
}

// -------------------------
// /ota/* endpoints
// -------------------------

static void registerOtaRoutes(AsyncWebServer &server, AppConfig &cfg)
{
    server.on("/ota/run", HTTP_GET, [&cfg](AsyncWebServerRequest *request)
              {
        std::string fwUrl = cfg.boot.remote.otaUrl;
        
        // Trim whitespace from both ends
        fwUrl.erase(0, fwUrl.find_first_not_of(" \t\n\r"));
        fwUrl.erase(fwUrl.find_last_not_of(" \t\n\r") + 1);

        if (fwUrl.empty()) {
            request->send(400, "text/plain", "Missing or empty ota URL (gConfig.boot.remote.otaUrl)");
            return;
        }

        char buf[256];
        snprintf(buf, sizeof(buf), "OTA: requested via /ota/run, URL = %s\n", fwUrl.c_str());
        logger.log(buf);

        // schedule OTA (run in loop() to avoid async_tcp WDT)
        g_otaUrl = String(fwUrl.c_str());
        g_otaRequested = true;

        std::string response = "OTA scheduled from " + fwUrl + "\nDevice will reboot if update succeeds. \n";
        request->send(200, "text/plain", response.c_str()); });
}
// -------------------------
// /mqtt/* endpoints
// -------------------------

static String htmlEscape(const String &in)
{
    String out;
    out.reserve(in.length());
    for (size_t i = 0; i < in.length(); i++)
    {
        char c = in[i];
        if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '&') out += "&amp;";
        else if (c == '\'') out += "&#39;";
        else out += c;
    }
    return out;
}

static void registerMqttRoutes(AsyncWebServer &server, AppConfig &cfg)
{
    // Kick off a ping of the configured broker, then redirect to the result page.
    // The check runs in its own task; the handler returns immediately.
    // exact(): a plain "/mqtt/ping" string matches ^/mqtt/ping(/.*)?$ in ESPAsyncWebServer 3.x,
    // which would swallow /mqtt/ping/result and redirect it to itself in a loop.
    server.on(AsyncURIMatcher::exact("/mqtt/ping"), HTTP_GET, [&cfg](AsyncWebServerRequest *request)
              {
        String host = String(cfg.mqtt.server.c_str());
        host.trim();
        if (host.isEmpty()) {
            request->send(400, "text/plain", "No MQTT broker configured (gConfig.mqtt.server is empty)");
            return;
        }
        if (hostPingStart(host, static_cast<uint16_t>(cfg.mqtt.port))) {
            logger.log("MQTT ping: started for " + host + "\n");
        }
        // If one is already running, just show its progress.
        request->redirect("/mqtt/ping/result"); });

    server.on("/mqtt/ping/result", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        HostPingResult r = hostPingSnapshot();
        const bool running = (r.state == HostPingResult::Running);

        String html;
        html.reserve(2048);
        html += "<!doctype html><html><head><meta charset='utf-8'/>"
                "<meta name='viewport' content='width=device-width, initial-scale=1'/>";
        if (running) html += "<meta http-equiv='refresh' content='1'/>";
        html += "<title>MQTT broker ping</title>"
                "<style>body{font-family:system-ui,-apple-system,Segoe UI,Roboto,Arial;margin:16px;}"
                "td{padding:4px 12px 4px 0;}.ok{color:#080;font-weight:600}.bad{color:#b00;font-weight:600}</style>"
                "</head><body><h2>MQTT broker ping</h2>";

        if (r.state == HostPingResult::Idle) {
            html += "<p>No ping has been run yet.</p>";
        } else {
            html += "<table>";
            html += "<tr><td>Host</td><td>" + htmlEscape(r.host) + ":" + String(r.port) + "</td></tr>";
            if (r.resolvedIp.length()) html += "<tr><td>Resolved IP</td><td>" + r.resolvedIp + "</td></tr>";

            if (running) {
                html += "<tr><td>Status</td><td>Running&hellip; (" + String(r.received) + " replies so far)</td></tr>";
            } else if (r.state == HostPingResult::Error) {
                html += "<tr><td>Status</td><td class='bad'>Error: " + htmlEscape(r.error) + "</td></tr>";
            } else {
                const bool icmpOk = r.received > 0;
                html += "<tr><td>ICMP</td><td class='" + String(icmpOk ? "ok" : "bad") + "'>" +
                        String(r.received) + "/" + String(r.transmitted) + " replies</td></tr>";
                if (icmpOk) {
                    html += "<tr><td>RTT min/avg/max</td><td>" + String(r.minMs) + " / " + String(r.avgMs) + " / " +
                            String(r.maxMs) + " ms</td></tr>";
                }
                if (r.tcpChecked) {
                    html += "<tr><td>TCP port " + String(r.port) + "</td><td class='" + String(r.tcpOk ? "ok" : "bad") + "'>" +
                            (r.tcpOk ? "open (" + String(r.tcpMs) + " ms)" : String("connect failed")) + "</td></tr>";
                }
                html += "<tr><td>Finished</td><td>" + String((millis() - r.finishedAtMs) / 1000) + " s ago</td></tr>";
            }
            html += "</table>";
            if (!running && r.state == HostPingResult::Done && r.received == 0 && r.tcpOk) {
                html += "<p>Note: no ICMP replies but the broker port is open; the host or network likely filters ping.</p>";
            }
        }

        html += "<p><a href='/mqtt/ping'>Run again</a> &middot; <a href='/routes'>Back to endpoints</a></p>"
                "</body></html>";
        request->send(200, "text/html", html); });
}

// -------------------------
// Station-mode UI endpoints
// -------------------------

static void registerStationUiRoutes(AsyncWebServer &server)
{
    logger.log("set web root /index.html...\n");

    registerRoutesIndex(server);

    // Route for root / web page
    server.on("/", HTTP_GET, [](AsyncWebServerRequest *request)
              { request->send(SPIFFS, "/index.html", "text/html", false, processor); });
    server.serveStatic("/", SPIFFS, "/");

    // Route to Prometheus Metrics Exporter
    server.on("/metrics", HTTP_GET, [](AsyncWebServerRequest *request)
              { request->send(200, "text/html", readAndGeneratePrometheusExport(locationName.c_str())); });

    server.on("/devicename", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        // keep endpoint name stable; returning locationName matches your newer pattern
        request->send(200, "text/html", String(locationName.c_str())); });

    server.on("/bssid", HTTP_GET, [](AsyncWebServerRequest *request)
              { request->send(200, "text/html", WiFi.BSSIDstr()); });

    server.on("/ip", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        String ip = (WiFi.status() == WL_CONNECTED) ? WiFi.localIP().toString() : WiFi.softAPIP().toString();
        request->send(200, "text/plain", ip); });

    server.on("/temperature", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        char buffer[32];
        float temperature = readDHTTemperature();
        snprintf(buffer, sizeof(buffer), "%.2f", temperature);
        request->send(200, "text/html", buffer); });

    server.on("/cht/temperature", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        char buffer[32];
        float chtTemp = NAN;
        float chtHum = NAN;

        if (envSensor.read(chtTemp, chtHum)) {
            snprintf(buffer, sizeof(buffer), "%.2f", chtTemp);
            request->send(200, "text/html", buffer);
        } else {
            request->send(500, "text/plain", "CHT read failed");
        } });

    server.on("/cht/humidity", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        char buffer[32];
        float chtTemp = NAN;
        float chtHum = NAN;

        if (envSensor.read(chtTemp, chtHum)) {
            snprintf(buffer, sizeof(buffer), "%.2f", chtHum);
            request->send(200, "text/html", buffer);
        } else {
            request->send(500, "text/plain", "CHT read failed");
        } });

    // copy/paste from setup section for AP -- changing URL path
    // todo: consolidate this copied code
    server.on("/manage", HTTP_GET, [](AsyncWebServerRequest *request)
              { request->send(SPIFFS, "/wifimanager.html", "text/html", false, processor); });

    server.on("/version", HTTP_GET, [](AsyncWebServerRequest *request)
              { request->send(200, "text/html", version); });

    server.on("/onewire", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        String result = printDS18b20();
        request->send(200, "text/html", result); });

    // todo: find out why some readings provide 129 now, and on prev commit, they returned -127 for same bad reading. Now, the method below return -127, but this one is now 129. Odd. Aug19 '23
    server.on("/onewiretempt", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        temptSensor.requestTemperatures();
        TemperatureReading *readings = temptSensor.getTemperatureReadings(gConfig.sensors.w1);
        request->send(200, "text/html", SendHTML(readings, MAX_READINGS)); });

    // todo: find out why some readings provide -127
    server.on("/onewiremetrics", HTTP_GET, [](AsyncWebServerRequest *request)
              {
        temptSensor.requestTemperatures();
        TemperatureReading *readings = temptSensor.getTemperatureReadings(gConfig.sensors.w1);
        request->send(200, "text/html", buildPrometheusMultiTemptExport(readings)); });

    // Legacy HTML POST handler remains for now.
    // You said you want to retire it; we’ll remove after bootstrap JSON migration is solid.
    server.on("/", HTTP_POST, [](AsyncWebServerRequest *request)
              {
        handlePostParameters(request);
        request->send(200, "text/plain", "Done. ESP will restart, connect to your AP");
        delay(mainDelay.toInt()); // delay(3000);
        ESP.restart(); });
}

// -------------------------
// AP-mode UI endpoints
// -------------------------

static void registerApUiRoutes(AsyncWebServer &server)
{
    server.on("/", HTTP_GET, [](AsyncWebServerRequest *request)
              { request->send(SPIFFS, "/wifimanager.html", "text/html", false, processor); });

    server.serveStatic("/", SPIFFS, "/"); // for things such as CSS

    // Legacy HTML POST handler remains for now.
    // You said you want JSON-only; we’ll remove this after bootstrap migration is in.
    server.on("/", HTTP_POST, [](AsyncWebServerRequest *request)
              {
        handlePostParameters(request);
        request->send(200, "text/plain", "Done. ESP will restart, connect to your AP");
        delay(3000);
        logger.log("Updated. Now restarting...\n");
        ESP.restart(); });
}

// ---- Public API ----

void registerWebRoutesStation(AsyncWebServer &server, AppConfig &cfg)
{
    // Keep groupings stable and obvious:
    // 1) UI / metrics routes
    registerStationUiRoutes(server);

    // 2) /config/*
    registerConfigRoutesCommon(server);

    // 3) /device/*
    registerDeviceRoutes(server);

    // 4) /ota/*
    registerOtaRoutes(server, cfg);

    // 5) /mqtt/*
    registerMqttRoutes(server, cfg);
}

void registerWebRoutesAp(AsyncWebServer &server, AppConfig &cfg)
{
    (void)cfg;
    // 0
    registerStationUiRoutes(server);

    // 1) /config/*
    registerConfigRoutesCommon(server);

    // 2) /device/*
    registerDeviceRoutes(server);

    // 3) AP UI routes
    registerApUiRoutes(server);
}
