#include "printer_state.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>

namespace {

using Json = std::unique_ptr<cJSON, decltype(&cJSON_Delete)>;

Json Parse(const char* json) {
    Json parsed(cJSON_Parse(json), cJSON_Delete);
    assert(parsed);
    return parsed;
}

struct Fixture {
    std::vector<PrinterAlert> events;
    PrinterState printer{[this](PrinterAlert alert) { events.push_back(alert); }};

    bool Status(const char* json, int64_t now, bool snapshot = false) {
        return printer.ObserveStatus(Parse(json).get(), snapshot, now);
    }

    void History(const char* json, int64_t now) {
        printer.ObserveHistoryPage(Parse(json).get(), now);
    }

    void HistoryEvent(const char* json, int64_t now) {
        printer.ObserveHistoryEvent(Parse(json).get(), now);
    }

    void Expect(std::initializer_list<PrinterAlert> expected) {
        assert(events == std::vector<PrinterAlert>(expected));
        events.clear();
    }
};

void TestLiveEventsAndHistoryDeduplication() {
    Fixture f;
    assert(f.Status(R"({"webhooks":{"state":"ready"},"print_stats":{"state":"standby"}})", 10, true));
    f.History(R"([{"job_id":"000001","start_time":100,"filename":"old.gcode","status":"completed"}])", 20);
    f.Expect({});

    f.HistoryEvent(R"({"action":"added","job":{"job_id":"000002","start_time":200,"filename":"a.gcode","status":"in_progress"}})", 100);
    f.Status(R"({"print_stats":{"state":"printing","filename":"a.gcode","print_duration":120,"info":{"current_layer":2,"total_layer":20}},"virtual_sdcard":{"progress":0.20},"heater_bed":{"temperature":60,"target":60},"extruder3":{"temperature":205,"target":210}})", 110);
    f.Expect({PrinterAlert::Started});
    f.Status(R"({"virtual_sdcard":{"progress":0.25},"print_stats":{"info":{"current_layer":3}}})", 120);
    assert(f.printer.Reading().print_state == "printing");
    assert(f.printer.Reading().filename == "a.gcode");
    assert(f.printer.Reading().progress == 0.25);
    assert(f.printer.Reading().total_layers == 20);
    assert(f.printer.Reading().nozzles[3].current == 205);
    f.Expect({});

    f.Status(R"({"print_stats":{"state":"paused"}})", 130);
    f.Status(R"({"print_stats":{"state":"paused"}})", 140);
    f.Expect({PrinterAlert::Paused});
    f.Status(R"({"print_stats":{"state":"printing"}})", 150);
    f.Expect({PrinterAlert::Resumed});

    // Job history wins over the raw print state, even if status arrives first.
    f.Status(R"({"print_stats":{"state":"complete"}})", 200);
    f.Expect({});
    f.HistoryEvent(R"({"action":"finished","job":{"job_id":"000002","start_time":200,"filename":"a.gcode","status":"cancelled"}})", 210);
    f.Expect({PrinterAlert::Cancelled});
    f.History(R"([{"job_id":"000002","start_time":200,"filename":"a.gcode","status":"cancelled"}])", 220);
    f.printer.Tick(6000);
    f.Expect({});

    // The same filename can be printed again. History may arrive before state.
    f.HistoryEvent(R"({"action":"added","job":{"job_id":"000003","start_time":300,"filename":"a.gcode","status":"in_progress"}})", 7000);
    f.Status(R"({"print_stats":{"state":"printing","filename":"a.gcode"}})", 7100);
    f.HistoryEvent(R"({"action":"finished","job":{"job_id":"000003","start_time":300,"filename":"a.gcode","status":"completed"}})", 7200);
    f.Status(R"({"print_stats":{"state":"complete"}})", 7300);
    f.printer.Tick(13000);
    f.Expect({PrinterAlert::Started, PrinterAlert::Completed});
}

void TestReconnectAndHistoryCatchup() {
    Fixture f;
    f.Status(R"({"webhooks":{"state":"ready"},"print_stats":{"state":"printing","filename":"already-running.gcode"},"virtual_sdcard":{"progress":0.4}})", 100, true);
    f.History(R"([{"job_id":"000011","start_time":200,"filename":"already-running.gcode","status":"in_progress"},{"job_id":"000010","start_time":100,"filename":"old.gcode","status":"completed"}])", 110);
    f.Expect({});
    f.printer.Unavailable("connection lost", 1000);
    f.printer.Tick(30999);
    f.Expect({});
    Json offline(cJSON_CreateObject(), cJSON_Delete);
    f.printer.Reading().AddToJson(offline.get(), 31000);
    assert(cJSON_IsFalse(cJSON_GetObjectItem(offline.get(), "online")));
    assert(!cJSON_GetObjectItem(offline.get(), "progress_percent"));
    assert(!cJSON_GetObjectItem(offline.get(), "filename"));
    f.printer.Tick(31000);
    f.printer.Tick(60000);
    f.Expect({PrinterAlert::Offline});

    assert(!f.Status(R"({"webhooks":{"state":"shutdown","state_message":"not ready"},"print_stats":{"state":"standby"}})", 61000, true));
    f.Expect({});
    assert(f.Status(R"({"webhooks":{"state":"ready"},"print_stats":{"state":"standby"}})", 62000, true));
    f.Expect({PrinterAlert::Online});
    f.History(R"([{"job_id":"000011","start_time":200,"filename":"already-running.gcode","status":"completed"},{"job_id":"000012","start_time":300,"filename":"second.gcode","status":"error"}])", 62100);
    f.Expect({PrinterAlert::Completed, PrinterAlert::Error});
    f.History(R"([{"job_id":"000011","start_time":200,"filename":"already-running.gcode","status":"completed"},{"job_id":"000012","start_time":300,"filename":"second.gcode","status":"error"}])", 62200);
    f.Expect({});
    f.printer.Unavailable("short loss", 63000);
    f.Status(R"({"webhooks":{"state":"ready"},"print_stats":{"state":"standby"}})", 64000, true);
    f.Expect({});
}

void TestTerminalFallback() {
    Fixture f;
    f.Status(R"({"webhooks":{"state":"ready"},"print_stats":{"state":"standby"}})", 100, true);
    f.printer.HistoryUnavailable();
    f.Status(R"({"print_stats":{"state":"printing","filename":"a.gcode"}})", 200);
    f.Status(R"({"print_stats":{"state":"complete"}})", 300);
    f.Expect({PrinterAlert::Started, PrinterAlert::Completed});
    f.HistoryEvent(R"({"action":"finished","job":{"job_id":"000001","start_time":100,"filename":"a.gcode","status":"completed"}})", 400);
    f.History(R"([{"job_id":"000001","start_time":100,"filename":"a.gcode","status":"completed"}])", 500);
    f.Expect({});
    f.HistoryEvent(R"({"action":"added","job":{"job_id":"000002","start_time":200,"filename":"b.gcode","status":"in_progress"}})", 600);
    f.Status(R"({"print_stats":{"state":"printing","filename":"b.gcode"}})", 700);
    f.Status(R"({"print_stats":{"state":"error"}})", 800);
    f.printer.Tick(5800);
    f.Expect({PrinterAlert::Started, PrinterAlert::Error});
    f.HistoryEvent(R"({"action":"finished","job":{"job_id":"000002","start_time":200,"filename":"b.gcode","status":"error"}})", 5900);
    f.History(R"([{"job_id":"000002","start_time":200,"filename":"b.gcode","status":"error"}])", 6000);
    f.Expect({});
}

void TestExceptionDeduplication() {
    Fixture f;
    f.Status(R"({"webhooks":{"state":"ready"},"print_stats":{"state":"paused","filename":"a.gcode","exception":{"level":3,"id":1,"index":0,"code":7,"message":"Filament runout"}}})", 100, true);
    f.Status(R"({"virtual_sdcard":{"progress":0.2}})", 40000);
    f.Expect({});
    f.Status(R"({"print_stats":{"state":"printing","exception":null}})", 40100);
    f.Expect({PrinterAlert::Resumed});
    auto exception = Parse(R"({"level":3,"id":1,"index":0,"code":7,"message":"Filament runout"})");
    f.printer.ObserveException(exception.get(), 41000);
    f.printer.ObserveException(exception.get(), 41001);
    f.Status(R"({"print_stats":{"state":"paused","exception":{"level":3,"id":1,"index":0,"code":7,"message":"Filament runout"}}})", 41002);
    f.Status(R"({"virtual_sdcard":{"progress":0.21}})", 81000);
    f.Expect({PrinterAlert::Error, PrinterAlert::Paused});
    assert(f.printer.Reading().detail.find("0003-0001-0000-0007") != std::string::npos);
    f.Status(R"({"print_stats":{"state":"printing"}})", 82000);
    f.Expect({PrinterAlert::Resumed});
    assert(f.printer.Reading().detail.empty());
}

void TestRemainingEstimate() {
    PrinterReading reading;
    reading.online = true;
    reading.print_state = "printing";
    reading.duration = 120;
    reading.progress = 0.25;
    assert(reading.EstimatedRemainingSeconds() == 360);

    Json json(cJSON_CreateObject(), cJSON_Delete);
    reading.AddToJson(json.get(), 0);
    assert(cJSON_GetObjectItem(json.get(), "estimated_remaining_seconds")->valuedouble == 360);

    reading.print_state = "paused";
    assert(reading.EstimatedRemainingSeconds() == 360);
    reading.progress = 0.04;
    assert(!reading.EstimatedRemainingSeconds());
    reading.progress = 0.25;
    reading.duration = 59;
    assert(!reading.EstimatedRemainingSeconds());
    reading.duration = 120;
    reading.online = false;
    assert(!reading.EstimatedRemainingSeconds());
    reading.online = true;
    reading.print_state = "complete";
    assert(!reading.EstimatedRemainingSeconds());
}

}  // namespace

int main() {
    TestLiveEventsAndHistoryDeduplication();
    TestReconnectAndHistoryCatchup();
    TestTerminalFallback();
    TestExceptionDeduplication();
    TestRemainingEstimate();
    std::cout << "printer_state tests passed\n";
}
