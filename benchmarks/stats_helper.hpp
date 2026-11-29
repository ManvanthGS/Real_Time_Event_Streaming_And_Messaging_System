#pragma once

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <vector>

namespace benchmark {

struct LatencyStats
{
    size_t count{0};
    double min_us{0.0};
    double p50_us{0.0};
    double p90_us{0.0};
    double p99_us{0.0};
    double p999_us{0.0};
    double max_us{0.0};
    double mean_us{0.0};
    double stddev_us{0.0};

    static LatencyStats compute(std::vector<double>& samples_us)
    {
        LatencyStats stats;
        if (samples_us.empty())
        {
            return stats;
        }

        stats.count = samples_us.size();
        std::sort(samples_us.begin(), samples_us.end());

        stats.min_us = samples_us.front();
        stats.max_us = samples_us.back();

        auto percentile = [&](double p) -> double {
            size_t idx = static_cast<size_t>(std::ceil(p * stats.count)) - 1;
            if (idx >= stats.count) idx = stats.count - 1;
            return samples_us[idx];
        };

        stats.p50_us = percentile(0.50);
        stats.p90_us = percentile(0.90);
        stats.p99_us = percentile(0.99);
        stats.p999_us = percentile(0.999);

        double sum = std::accumulate(samples_us.begin(), samples_us.end(), 0.0);
        stats.mean_us = sum / stats.count;

        double accum = 0.0;
        for (double d : samples_us)
        {
            accum += (d - stats.mean_us) * (d - stats.mean_us);
        }
        stats.stddev_us = std::sqrt(accum / stats.count);

        return stats;
    }

    void print(const std::string& title) const
    {
        std::cout << "\n======================================================\n";
        std::cout << "  " << title << "\n";
        std::cout << "======================================================\n";
        std::cout << std::fixed << std::setprecision(2);
        std::cout << "  Samples:        " << count << "\n";
        std::cout << "  Min Latency:    " << min_us << " us\n";
        std::cout << "  p50 (Median):   " << p50_us << " us\n";
        std::cout << "  p90:            " << p90_us << " us\n";
        std::cout << "  p99:            " << p99_us << " us\n";
        std::cout << "  p99.9:          " << p999_us << " us\n";
        std::cout << "  Max Latency:    " << max_us << " us\n";
        std::cout << "  Mean:           " << mean_us << " us\n";
        std::cout << "  Std Dev:        " << stddev_us << " us\n";
        std::cout << "======================================================\n";
    }
};

} // namespace benchmark
