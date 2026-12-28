#include "chat-interface/chat_cli.hpp"
#include <stdexcept>
#include <thread>

// Exercise actual ncurses render + worker join in a pseudo-terminal.
int main(int argc, char** argv) {
    const bool partial = argc == 2 && std::string(argv[1]) == "partial";
    int calls = 0;
    bool valid = false;
    simulacrum::ui::ChatCLI cli({"M1","delivery test"},
        [&](const std::string&, auto&, const auto& callbacks) -> std::string {
            callbacks.on_token("Terkirim");
            if (partial) {
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
                throw std::runtime_error("Simulated interruption");
            }
            return "Terkirim lengkap";
        });
    cli.set_delivery_handler([&](const std::string& text, bool complete) {
        ++calls;
        valid = complete != partial && text == (partial ? "Terkirim" : "Terkirim lengkap");
    });
    cli.run("halo");
    return calls == 1 && valid ? 0 : 1;
}
