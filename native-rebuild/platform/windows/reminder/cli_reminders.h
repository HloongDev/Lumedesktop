#pragma once
#include "core/settings/file_store.h"
#include "core/todo/todo_types.h"
#include <functional>
#include <string_view>

namespace lume::platform::windows {
struct CliReminder {
    std::string id, title = "Lume", message, channel = "auto";
    todo::Millis nextAt = 0, intervalMs = 0;
    unsigned remaining = 1; // Zero means repeat until cancelled.
};

std::string AgentReminderPrompt(const std::string& executable, bool english);

// One writer, the shell UI thread. The CLI passes arguments, never paths
// or executable actions. A successful add/cancel is already durable.
class CliReminders {
  public:
    CliReminders(settings::IFileStore&, std::string path, const todo::ILocalTimePort&);
    std::string Execute(std::string_view request, todo::Millis now, bool* changed = nullptr);
    static std::string Preview(std::string_view request, todo::Millis now, const todo::ILocalTimePort&);
    std::optional<std::wstring> HandlePage(std::wstring_view message, todo::Millis now,
                                           const std::function<bool()>& copyPrompt, bool& changed);
    // Return the next wake-up for the existing local reminder timer.
    std::optional<todo::Millis> Tick(todo::Millis now, const std::function<bool(const CliReminder&)>& deliver);

  private:
    struct Command;
    const char* Apply(Command&, todo::Millis now);
    bool Load();
    struct Options {
        bool paused = false;
        std::string defaultChannel = "auto";
    };
    bool Save(const std::vector<CliReminder>&, const Options&);
    settings::IFileStore& files_;
    std::string path_;
    const todo::ILocalTimePort& time_;
    std::vector<CliReminder> jobs_;
    Options options_;
    bool loaded_ = false, dirty_ = false;
};
} // namespace lume::platform::windows
