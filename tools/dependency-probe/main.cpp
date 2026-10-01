#include <mz.h>
#include <mz_strm.h>
#include <mz_zip.h>
#include <mz_zip_rw.h>
#include <spdlog/sinks/rotating_file_sink.h>
#include <spdlog/spdlog.h>
#include <array>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>

static void deleteReader(void *reader) { mz_zip_reader_delete(&reader); }

int main(int argc, char **argv) {
    try {
        const std::array<int, 5> methods{0, 8, 12, 14, 93};
        if (argc != 6)
            throw std::runtime_error("Expected five compression fixtures");
        for (int index = 0; index < 5; ++index) {
            std::unique_ptr<void, decltype(&deleteReader)> reader(mz_zip_reader_create(), deleteReader);
            mz_zip_file *info = nullptr;
            if (!reader || mz_zip_reader_set_recover(reader.get(), 0) != MZ_OK
                    || mz_zip_reader_open_file(reader.get(), argv[index + 1]) != MZ_OK
                    || mz_zip_reader_goto_first_entry(reader.get()) != MZ_OK
                    || mz_zip_reader_entry_get_info(reader.get(), &info) != MZ_OK)
                throw std::runtime_error("Fixture open failed");
            if (!info || info->compression_method != methods[index]
                    || info->uncompressed_size != 4 || (info->flag & 1) != 0)
                throw std::runtime_error("Fixture contract mismatch");
            std::array<char, 4> payload{};
            if (mz_zip_reader_entry_save_buffer(reader.get(), payload.data(), payload.size()) != MZ_OK
                    || std::string(payload.data(), payload.size()) != "AIMe"
                    || mz_zip_reader_close(reader.get()) != MZ_OK)
                throw std::runtime_error("Compression backend failed");
        }
        const auto directory = std::filesystem::path(argv[1]).parent_path();
        const auto logPath = directory / "rotation.log";
        auto sink = std::make_shared<spdlog::sinks::rotating_file_sink_mt>(logPath.wstring(), 256, 2, true);
        auto logger = std::make_shared<spdlog::logger>("probe", sink);
        for (int index = 0; index < 30; ++index)
            logger->info("dependency probe {}", index);
        logger->flush();
        if (!std::filesystem::exists(directory / "rotation.1.log")
                || std::filesystem::file_size(logPath) > 256)
            throw std::runtime_error("Bounded log rotation failed");
        std::puts("Dependency probe passed: ZIP methods 0/8/12/14/93 and bounded rotating log.");
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "Dependency probe failed: %s\n", error.what());
        return 1;
    }
}
