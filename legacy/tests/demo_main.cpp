#include "chat-interface/chat_cli.hpp"
#include "chat-interface/layout_presets.hpp"
#include <iostream>

int main() {
    using namespace llamaseed::ui;

    AppInfo info;

    InputProcessor proc = nullptr;

    CommandHandler cmd = [](const std::string& cmd) -> bool {
        std::cout << "Command: " << cmd << "\n";
        return true;
    };

    ChatCLI cli(info, proc, cmd);
    cli.run();

    return 0;
}
