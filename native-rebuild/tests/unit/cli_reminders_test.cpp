#include "platform/windows/reminder/cli_reminders.h"
#include "platform/windows/reminder/cli_transport.h"
#include "platform/windows/text_util.h"
#include "todo_test_support.h"
#include "vendor/nlohmann/json.hpp"

using namespace lume::platform::windows;
using todo_test::At;
using todo_test::Expect;
using Json = nlohmann::json;

void AgentPage() {
    const auto now = At(2026, 12, 31, 23, 55);
    todo_test::Utc time;
    todo_test::Files files;
    const std::string path = "cli-reminders.json";
    files.data[path] = R"({"version":1,"jobs":[]})";
    CliReminders queue(files, path, time);
    bool changed = false, copied = false;
    const auto page = [&](CliReminders& target, Json request) {
        request["version"] = 1;
        request["scope"] = "agent-reminders";
        const auto reply = target.HandlePage(lume::text::Wide(request.dump()), now, [&] { return copied = true; }, changed);
        return reply ? Json::parse(lume::text::Utf8(*reply)) : Json{};
    };
    const auto snapshot = page(queue, {{"action", "snapshot"}});
    Expect(!changed && snapshot["paused"] == false && snapshot["defaultChannel"] == "auto" &&
           snapshot["jobs"].empty(), "old schedules load without preferences");
    Expect(page(queue, {{"action", "copyPrompt"}, {"text", "untrusted"}}).is_null() && !copied &&
           page(queue, {{"action", "copyPrompt"}})["error"] == "" && copied && !changed,
           "copy uses only a trusted host prompt");
    for (const bool english : {false, true}) {
        const auto prompt = AgentReminderPrompt(R"(D:\测试 目录\LumeNotify.exe)", english);
        for (const auto word : {"测试 目录", "LumeNotify.exe", "--at", "--after", "--every", "--count",
                                "--channel", "scheduled", "paused", "cancel", "list"})
            Expect(prompt.find(word) != std::string::npos, "prompt documents the local executable and CLI");
    }
    const Json pause{{"action", "configure"}, {"paused", true}, {"defaultChannel", "tray"}};
    Expect(page(queue, pause)["paused"] == true && changed, "pause and default channel persist");
    const auto added = Json::parse(queue.Execute(R"(["add","--message","New","--id","news"])", now));
    Expect(added["paused"] == true && added["reminder"]["channel"] == "tray", "CLI honors page options");
    const auto explicitAuto = Json::parse(queue.Execute(R"(["add","--message","Auto","--channel","auto"])", now));
    Expect(explicitAuto["reminder"]["channel"] == "auto", "an explicit auto overrides the default");
    CliReminders restart(files, path, time);
    const auto restored = page(restart, {{"action", "snapshot"}});
    Expect(restored["paused"] == true && restored["defaultChannel"] == "tray" && restored["jobs"].size() == 2,
           "CLI jobs and settings are visible after restart");
    unsigned shown = 0;
    const auto deliver = [&](const CliReminder&) { ++shown; return true; };
    Expect(!restart.Tick(now, deliver) && shown == 0, "paused delivery arms no timer");
    Expect(page(restart, {{"action", "cancel"}, {"id", "news"}})["jobs"].size() == 1 && changed,
           "page can cancel a job submitted from the CLI while paused");
    const Json add{{"action", "add"}, {"message", "喝水"}, {"mode", "every"}, {"when", "20m"}, {"count", "3"}};
    const auto repeat = page(restart, add);
    Expect(repeat["jobs"][1]["remaining"] == 3 && repeat["jobs"][1]["intervalMs"] == 1200000 && changed,
           "page schedules a finite repeat via the CLI parser");
    auto bad = add;
    bad["mode"] = "channel";
    Expect(page(restart, bad).is_null() && !changed, "page cannot supply arbitrary options");
    bad = add;
    bad["when"] = "1s";
    Expect(page(restart, bad)["error"] == "invalid-interval" && !changed, "page respects interval bounds");
    const Json resume{{"action", "configure"}, {"paused", false}, {"defaultChannel", "island"}};
    files.fail = "write:cli-reminders.json.tmp";
    const auto failed = page(restart, resume);
    Expect(failed["error"] == "save-failed" && failed["paused"] == true && !changed,
           "failed saves leave the prior preferences active");
    files.fail.clear();
    Expect(page(restart, resume)["paused"] == false && changed, "resume persisted");
    Expect(restart.Tick(now + 3600000, deliver) == now + 4800000 && shown == 2,
           "resume delivers each overdue job once");
    const auto listed = Json::parse(restart.Execute(R"(["list"])", now));
    Expect(listed["jobs"].size() == 1 && listed["jobs"][0]["channel"] == "tray" &&
           listed["jobs"][0]["remaining"] == 2 && listed["defaultChannel"] == "island",
           "default changes do not redirect existing jobs");
}

int main() {
    AgentPage();
    const auto now = At(2026, 12, 31, 23, 55);
    todo_test::Utc time;
    todo_test::Files files;
    const std::string path = "cli-reminders.json";
    CliReminders queue(files, path, time);
    const auto run = [&](const Json& args) { return Json::parse(queue.Execute(args.dump(), now)); };
    auto delivered = 0;
    const auto deliver = [&](const CliReminder&) {
        ++delivered;
        return true;
    };
    Expect(!queue.Tick(now, deliver) && files.data.empty(), "idle queue needs no timer or initial file");
    for (const auto& input : std::vector<Json>{{},
                                               {"list", "extra"},
                                               {"add"},
                                               {"add", "--message", " "},
                                               {"add", "--message", "a\nb"},
                                               {"add", "--message", "foo", "--message", "bar"},
                                               {"add", "--message", "test", "--channel", "unknown"},
                                               {"add", "--message", "test", "--after", "0h"},
                                               {"add", "--message", "test", "--after", "1000000000000s"},
                                               {"add", "--message", "test", "--every", "9s"},
                                               {"add", "--message", "test", "--count", "2"},
                                               {"add", "--message", "test", "--every", "10s", "--count", "0"},
                                               {"add", "--message", "test", "--after", "5m", "--at", "12:00"},
                                               {"add", "--message", "test", "--at", "24:00"},
                                               {"add", "--message", "test", "--at", "2026-02-29T12:00"},
                                               {"add", "--message", "test", "--at", "2026-12-31T16:00"},
                                               {"add", "--message", "test", "--id", "../x"},
                                               {"add", "--message", "test", "--run", "program"},
                                               {"add", "--message", 55}}) {
        Expect(run(input)["ok"] == false, "malformed requests fail closed");
    }
    Expect(files.data.empty(), "invalid arguments cannot write");
    bool changed = true;
    queue.Execute(R"(["list"])", now, &changed);
    Expect(!changed && files.data.empty(), "listing does not refresh scheduling or create storage");
    const auto preview =
        Json::parse(CliReminders::Preview(R"(["add","--message","开会","--at","00:10:05"])", now, time));
    Expect(preview["reminder"]["nextAt"] == At(2027, 1, 1, 0, 10, 5) && files.data.empty(),
           "clock-only request rolls into tomorrow");
    const auto dated =
        run({"add", "--message", "Meeting", "--id", "meet", "--at", "2027-02-28T09:30", "--channel", "tray"});
    Expect(dated["reminder"]["nextAt"] == At(2027, 2, 28, 9, 30), "date and time use the injected local clock");
    Expect(run({"add", "--message", "Duplicate", "--id", "meet"})["error"] == "duplicate-id",
           "duplicate ids do not overwrite");
    files.fail = "rename:cli-reminders.json.tmp:cli-reminders.json";
    Expect(run({"cancel", "meet"})["error"] == "save-failed" && run({"list"})["jobs"].size() == 1,
           "failed cancel is rolled back");
    files.fail.clear();
    Expect(run({"cancel", "meet"})["ok"] == true && run({"cancel", "meet"})["error"] == "not-found",
           "cancel by id");
    Expect(run({"add", "--title", "提醒", "--message", "喝水", "--id", "water", "--after", "15m", "--every", "1h",
                "--count", "2", "--channel", "island"})["ok"] == true,
           "combined relative start and finite recurrence");
    CliReminders restored(files, path, time);
    const auto first = now + 900000;
    Expect(restored.Tick(now, deliver) == first && delivered == 0, "pending reminder survives a restart");
    Expect(restored.Tick(first, [](const auto&) { return false; }) > first,
           "temporarily unavailable surface gets a delayed retry");
    const auto second = restored.Tick(first + 30000, [&](const CliReminder& job) {
        Expect(job.channel == "island" && job.title == "提醒" && job.message == "喝水",
               "Unicode and channel round-trip");
        return deliver(job);
    });
    Expect(second == first + 3600000 && delivered == 1, "retry does not shift the repeat cadence");
    Expect(!restored.Tick(*second + 5 * 3600000, deliver) && delivered == 2,
           "no replay burst after sleep, stops at count");
    const auto repeat =
        Json::parse(restored.Execute(R"(["add","--message","Pause","--every","1m","--id","pause"])", now));
    Expect(repeat["reminder"]["nextAt"] == now + 60000 && repeat["reminder"]["remaining"] == 0,
           "repeat alone waits one interval");
    Expect(restored.Tick(now + 600000, deliver) == now + 660000 && delivered == 3,
           "infinite repeat coalesces missed intervals");
    Expect(Json::parse(restored.Execute(R"(["cancel","pause"])", now))["ok"] == true, "stop infinite repeat");
    restored.Execute(R"(["add","--message","Now","--channel","popup"])", now);
    files.fail = "write:cli-reminders.json.tmp";
    Expect(restored.Tick(now, deliver) > now && delivered == 4, "failed delivery write schedules a save retry");
    files.fail.clear();
    Expect(!restored.Tick(now + 30000, deliver) && delivered == 4, "retry saves without re-presenting");
    const auto firstId =
        Json::parse(restored.Execute(R"(["add","--message","a"])", now, &changed))["reminder"]["id"];
    const auto secondId = Json::parse(restored.Execute(R"(["add","--message","b"])", now))["reminder"]["id"];
    Expect(changed && firstId.is_string() && secondId.is_string() && firstId != secondId,
           "concurrent clients get distinct ids");
    auto corrupt = Json::parse(files.data[path]);
    corrupt["jobs"][0]["remaining"] = UINT64_MAX;
    files.data[path] = corrupt.dump();
    CliReminders oversized(files, path, time);
    Expect(Json::parse(oversized.Execute(R"(["list"])", now))["error"] == "load-failed",
           "invalid unsigned counts never wrap");
    files.data[path] = R"({"version":1,"jobs":[{"id":"broken"}]})";
    CliReminders damaged(files, path, time);
    Expect(Json::parse(damaged.Execute(R"(["add","--message","new"])", now))["error"] == "load-failed" &&
               files.data[path].find("broken") != std::string::npos,
           "corrupt files are never overwritten");
    COPYDATASTRUCT packet{cli_transport::Request, cli_transport::MaxRequest + 1, &delivered};
    Expect(cli_transport::Read(&packet, cli_transport::Request).empty(), "bounded command transport");
    packet.cbData = 1;
    Expect(cli_transport::Read(&packet, cli_transport::Reply).empty(), "requests and replies have distinct tags");
    std::cout << "CLI reminder scheduling and persistence passed\n";
}
