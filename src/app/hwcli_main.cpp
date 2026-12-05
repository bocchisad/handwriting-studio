#include "hw/cli/validate_profile.hpp"
#include "hw/cli/generate.hpp"
#ifdef HW_BUILD_GUI
#include "hw/cli/export.hpp"

#include <QByteArray>
#include <QGuiApplication>
#include <QtGlobal>

#include <chrono>
#include <csignal>
#include <stop_token>
#include <thread>
#endif

#include <iostream>
#include <string_view>
#include <vector>

#ifdef HW_BUILD_GUI
namespace {

volatile std::sig_atomic_t interrupt_requested = 0;

void request_cli_interrupt(int) noexcept
{
    interrupt_requested = 1;
}

int run_headless_export(int argc, char** argv)
{
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
        qputenv("QT_QPA_PLATFORM", QByteArrayLiteral("offscreen"));
    }
    QGuiApplication application{argc, argv};
    std::vector<std::string_view> arguments;
    if (argc > 1) {
        arguments.reserve(static_cast<std::size_t>(argc - 1));
        for (int index = 1; index < argc; ++index) arguments.emplace_back(argv[index]);
    }

    interrupt_requested = 0;
    std::signal(SIGINT, request_cli_interrupt);
    std::signal(SIGTERM, request_cli_interrupt);
    std::stop_source cancellation;
    std::jthread signal_monitor{[&](const std::stop_token stop_token) {
        while (!stop_token.stop_requested()) {
            if (interrupt_requested != 0) {
                cancellation.request_stop();
                return;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{20});
        }
    }};
    const auto progress = [&](const std::size_t, const std::size_t) {
        if (interrupt_requested != 0) cancellation.request_stop();
    };
    const int result = hw::cli::run_export_command(arguments, std::cout, std::cerr,
                                                    cancellation.get_token(), progress);
    signal_monitor.request_stop();
    return result;
}

} // namespace
#endif

int main(const int argc, char** argv)
{
    if (argc > 1 && std::string_view{argv[1]} == "export") {
#ifdef HW_BUILD_GUI
        return run_headless_export(argc, argv);
#else
        std::cerr << "CLI export requires a GUI-enabled build with Qt 6 Gui.\n";
        return 2;
#endif
    }

    std::vector<std::string_view> arguments;
    if (argc > 1) {
        arguments.reserve(static_cast<std::size_t>(argc - 1));
        for (int index = 1; index < argc; ++index) {
            arguments.emplace_back(argv[index]);
        }
    }
    if (!arguments.empty() && arguments.front() == "generate") {
        return hw::cli::run_generate_command(arguments, std::cout, std::cerr);
    }
    return hw::cli::run_validate_profile_command(arguments, std::cout, std::cerr);
}
