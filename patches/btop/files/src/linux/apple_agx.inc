// Apple AGX GPU telemetry via Aurora Linux sysfs.

namespace AppleAgx {

    using Values = std::unordered_map<std::string, uint64_t>;
    using Clock = std::chrono::steady_clock;

    struct Device {
        std::filesystem::path path;
        uint64_t previous_busy = 0;
        Clock::time_point previous_time{};
        bool baseline = false;
    };

    static std::vector<Device> devices;
    static size_t offset = 0;

    static std::vector<std::filesystem::path> temp_sensors;

    static void discover_temperatures()
    {
        temp_sensors.clear();
        std::error_code ec;

        for (const auto& hw :
             std::filesystem::directory_iterator(
                 "/sys/class/hwmon", ec)) {

            std::ifstream namefile(hw.path() / "name");
            std::string name;
            std::getline(namefile, name);

            if (name != "macsmc_hwmon")
                continue;

            std::error_code inner_ec;

            for (const auto& entry :
                 std::filesystem::directory_iterator(
                     hw.path(), inner_ec)) {

                auto filename =
                    entry.path().filename().string();

                if (!filename.starts_with("temp") ||
                    !filename.ends_with("_label"))
                    continue;

                std::ifstream label(entry.path());
                std::string sensor;
                std::getline(label, sensor);

                if (!sensor.starts_with("GPU "))
                    continue;

                auto input = hw.path() /
                    (filename.substr(
                        0, filename.size() - 6)
                        + "_input");

                std::ifstream value(input);
                long long reading;

                if (value >> reading) {
                    temp_sensors.push_back(input);

                    Logger::info(
                        "Apple GPU temperature: {}",
                        sensor);
                }
            }
        }
    }

    static long long gpu_temperature()
    {
        long long hottest = -1;

        for (const auto& path : temp_sensors) {
            std::ifstream file(path);
            long long millidegrees;

            if (file >> millidegrees &&
                millidegrees > 0 &&
                millidegrees < 150000) {

                hottest = std::max(
                    hottest, millidegrees);
            }
        }

        return hottest < 0
            ? -1
            : std::llround(hottest / 1000.0);
    }


    static Values read_values(
        const std::filesystem::path& path)
    {
        Values result;
        std::ifstream file(path);
        std::string line;

        while (std::getline(file, line)) {
            std::istringstream row(line);
            std::string key, value;

            if (!(row >> key >> value))
                continue;

            uint64_t number = 0;

            auto parsed = std::from_chars(
                value.data(),
                value.data() + value.size(),
                number);

            if (parsed.ec == std::errc{} &&
                parsed.ptr == value.data() + value.size())
                result[key] = number;
        }

        return result;
    }

    static long long percent(double value)
    {
        return std::llround(
            std::clamp(value, 0.0, 100.0));
    }

    void collect()
    {
        for (size_t i = 0; i < devices.size(); ++i) {
            auto& dev = devices[i];
            auto& gpu = gpus[offset + i];

            const auto stats =
                read_values(dev.path / "agx_stats");

            const auto memory =
                read_values(dev.path / "gpu_memory");

            const auto now = Clock::now();

            if (gpu.supported_functions.temp_info) {
                const auto temperature =
                    gpu_temperature();

                if (temperature >= 0)
                    gpu.temp.push_back(temperature);
            }

            if (gpu.supported_functions.gpu_utilization) {
                auto& history =
                    gpu.gpu_percent.at("gpu-totals");

                if (stats.contains("busy_ns")) {
                    const auto busy = stats.at("busy_ns");
                    long long utilization = 0;

                    if (dev.baseline &&
                        busy >= dev.previous_busy) {

                        const auto elapsed =
                            std::chrono::duration_cast<
                                std::chrono::nanoseconds>(
                                    now - dev.previous_time
                            ).count();

                        if (elapsed > 0)
                            utilization = percent(
                                100.0 *
                                (busy - dev.previous_busy)
                                / elapsed);
                    }

                    history.push_back(utilization);

                    dev.previous_busy = busy;
                    dev.previous_time = now;
                    dev.baseline = true;
                } else {
                    dev.baseline = false;
                }
            }

            if (gpu.supported_functions.gpu_clock &&
                stats.contains("requested_frequency_hz")) {

                gpu.gpu_clock_speed =
                    stats.at("requested_frequency_hz")
                    / 1000000;
            }

            if (gpu.supported_functions.pwr_state &&
                stats.contains("pstate")) {

                gpu.pwr_state = stats.at("pstate");
            }

            if (gpu.supported_functions.pwr_usage &&
                stats.contains("power_mw")) {

                gpu.pwr_usage = stats.at("power_mw");

                const auto previous_max =
                    gpu.pwr_max_usage;

                gpu.pwr_max_usage = std::max(
                    gpu.pwr_max_usage, gpu.pwr_usage);

                gpu_pwr_total_max +=
                    gpu.pwr_max_usage - previous_max;

                gpu.gpu_percent.at("gpu-pwr-totals")
                    .push_back(
                        gpu.pwr_max_usage > 0
                        ? percent(
                            100.0 * gpu.pwr_usage /
                            gpu.pwr_max_usage)
                        : 0);
            }

            if (gpu.supported_functions.mem_used &&
                memory.contains("user_committed") &&
                memory.contains("kernel_resident")) {

                gpu.mem_used =
                    memory.at("user_committed") +
                    memory.at("kernel_resident");

                if (gpu.supported_functions.mem_total &&
                    memory.contains("limit") &&
                    memory.at("limit") > 0) {

                    gpu.mem_total = memory.at("limit");

                    gpu.gpu_percent.at("gpu-vram-totals")
                        .push_back(percent(
                            100.0 * gpu.mem_used /
                            gpu.mem_total));
                }
            }
        }
    }

    bool init()
    {
        if (!devices.empty())
            return true;

        const std::filesystem::path root(
            "/sys/class/drm");

        std::error_code ec;

        discover_temperatures();

        offset = gpus.size();

        for (auto it =
                std::filesystem::directory_iterator(
                    root, ec);
             !ec && it !=
                std::filesystem::directory_iterator();
             it.increment(ec)) {

            const auto name =
                it->path().filename().string();

            if (!name.starts_with("card") ||
                name.size() <= 4 ||
                !std::all_of(
                    name.begin() + 4, name.end(),
                    [](char c) {
                        return c >= '0' && c <= '9';
                    }))
                continue;

            std::error_code path_error;

            const auto path =
                std::filesystem::canonical(
                    it->path() / "device", path_error);

            if (path_error)
                continue;

            const auto stats =
                read_values(path / "agx_stats");

            if (!stats.contains("busy_ns"))
                continue;

            if (std::any_of(
                    devices.begin(), devices.end(),
                    [&](const Device& d) {
                        return d.path == path;
                    }))
                continue;

            const auto memory =
                read_values(path / "gpu_memory");

            const bool has_memory =
                memory.contains("user_committed") &&
                memory.contains("kernel_resident");

            const bool has_limit =
                has_memory &&
                memory.contains("limit") &&
                memory.at("limit") > 0;

            devices.push_back(Device{.path = path});

            gpus.emplace_back();
            gpu_names.resize(gpus.size());

            gpu_names.back() =
                "Apple AGX (Shared RAM)";

            auto& gpu = gpus.back();

            gpu.supported_functions = {
                .gpu_utilization = true,
                .mem_utilization = false,
                .gpu_clock =
                    stats.contains("requested_frequency_hz"),
                .mem_clock = false,
                .pwr_usage = stats.contains("power_mw"),
                .pwr_state = stats.contains("pstate"),
                .temp_info = gpu_temperature() >= 0,
                .mem_total = has_limit,
                .mem_used = has_memory,
                .pcie_txrx = false,
                .encoder_utilization = false,
                .decoder_utilization = false
            };

            gpu.pwr_max_usage = 0;

            gpu.gpu_percent.at("gpu-totals")
                .push_back(0);

            gpu.gpu_percent.at("gpu-pwr-totals")
                .push_back(0);

            gpu.gpu_percent.at("gpu-vram-totals")
                .push_back(0);

            Logger::info(
                "Apple AGX telemetry found at {}",
                path.string());
        }

        collect();

        return !devices.empty();
    }
}
