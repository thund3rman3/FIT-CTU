/* CVUT 2023 - main file */
/* segmenter v1.6 */

#include "ConfigurationInput.h"
#include "DyXML_wrapper.h"
#include "MySegmenter.hpp"
#include "RuntimeLog.h"
#include <chrono>
#include <exception>
#include <filesystem>

namespace {

int execute_runs(const std::filesystem::path &config,
                 const std::filesystem::path &log_path) {
    std::filesystem::current_path(config.parent_path());
    segmenter_logging::info(
        "\nParameters: %s\nData/output base directory: %s\nRuntime log: %s\n",
        segmenter_port::to_utf8(config).c_str(),
        segmenter_port::to_utf8(std::filesystem::current_path()).c_str(),
        segmenter_port::to_utf8(log_path).c_str());

    const auto started = std::chrono::steady_clock::now();
    const std::string config_name = config.filename().string();
    DyXML_wrapper par(config_name.c_str(), "Segmenter");
    if (par.get_state() != IOPOK) {
        segmenter_logging::error("ERROR: parameter file could not be loaded. "
                                 "No images were processed.\n");
        return 1;
    }

    par.init_runs();
    segmenter_logging::info("Configured runs: %d\n", par.get_nrun());

    int completed = 0;
    while (par.next_run()) {
        segmenter_logging::info("\nRun %d/%d (XML section run_!%d)\n",
                                completed + 1, par.get_nrun(), par.get_run());
        MySegmenter seg;
        if (seg.run(par) != 0) {
            segmenter_logging::error(
                "ERROR: run failed. Successfully completed images: %d.\n",
                completed);
            return 1;
        }
        ++completed;
    }

    if (completed == 0 || completed != par.get_nrun()) {
        segmenter_logging::error(
            "ERROR: completed %d of %d configured runs. Check the run sections "
            "in the XML.\n",
            completed, par.get_nrun());
        return 1;
    }

    const double seconds = std::chrono::duration<double>(
                               std::chrono::steady_clock::now() - started)
                               .count();
    segmenter_logging::info(
        "\nSUCCESS: processed and saved %d image(s) in %.2f s.\n", completed,
        seconds);
    return 0;
}

} // namespace

// Main function - maintains processing loop and parameters
int main(int argc, char *argv[]) {
    segmenter_startup::ConsoleEncoding console_encoding;
    segmenter_logging::start();
    try {
        const auto log_path = std::filesystem::absolute("segmenter-run.log");
        segmenter_logging::info(
            "C++ segmenter\nStarted in: %s\n",
            segmenter_port::to_utf8(std::filesystem::current_path()).c_str());

        std::filesystem::path config;
        const auto selection =
            segmenter_startup::select_configuration(argc, argv, config);
        if (selection != segmenter_startup::Selection::selected)
            return selection == segmenter_startup::Selection::cancelled ? 0 : 1;

        return execute_runs(config, log_path);
    } catch (const std::exception &error) {
        segmenter_logging::error("ERROR: %s\n", error.what());
        return 1;
    }
}
