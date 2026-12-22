// Load banks together, then start every event and render it. This needs a
// game's own files, so it is not part of the automatic checks.
#include "OpenFmod/Studio/Runtime/Event.hpp"
#include "OpenFmod/Studio/Runtime/System.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <sstream>
#include <stdexcept>
namespace {
std::string text(const OpenFmod::Bank::Guid& id) {
    std::ostringstream result;
    result << std::hex << std::setfill('0');
    for (const int index : {3, 2, 1, 0, -1, 5, 4, -1, 7, 6, -1, 8, 9, -1, 10, 11, 12, 13, 14, 15}) {
        if (index < 0) result << '-';
        else result << std::setw(2) << static_cast<int>(id[static_cast<std::size_t>(index)]);
    }
    return result.str();
}
}
int main(int count, char** arguments) {
    if (count < 3) {
        std::cerr << "Usage: OpenFmodPlayBanks SECONDS[:PART/PARTS] BANK...\n";
        return 2;
    }
    // Parts split the events between processes: 0.1:0/4, 0.1:1/4, ...
    const std::string amount = arguments[1];
    const auto seconds = std::stod(amount);
    std::size_t part = 0;
    std::size_t parts = 1;
    if (const auto colon = amount.find(':'); colon != std::string::npos) {
        part = std::stoul(amount.substr(colon + 1));
        parts = std::stoul(amount.substr(amount.find('/', colon) + 1));
    }
    std::size_t failures = 0;
    OpenFmod::Studio::System system(48000);
    for (int index = 2; index < count; ++index) {
        try {
            std::ifstream file(arguments[index], std::ios::binary);
            if (!file) throw std::runtime_error("Cannot open the file");
            system.LoadBank(std::string(std::istreambuf_iterator<char>(file), {}));
        } catch (const std::exception& error) {
            std::cout << "bank " << arguments[index] << ": " << error.what() << '\n';
            ++failures;
        }
    }
    const auto events = system.GetEvents();
    std::size_t played = 0;
    std::size_t position = 0;
    std::size_t audible = 0;
    std::vector<float> block(960);
    for (const auto& id : events) {
        if (position++ % parts != part) continue;
        ++played;
        try {
            const auto event = system.CreateInstance(id);
            event->Start();
            float peak = 0;
            for (double time = 0; time < seconds && event->IsPlaying(); time += 0.01) {
                system.Render(block.data(), block.size() / 2);
                for (const auto sample : block) peak = std::max(peak, std::abs(sample));
            }
            if (peak > 0) ++audible;
            event->Stop(true);
        } catch (const std::exception& error) {
            std::string path;
            try { path = system.GetPath(id) + ' '; }
            catch (const std::exception&) {} // No string bank names it.
            std::cout << "event " << text(id) << ' ' << path << "- " << error.what() << '\n';
            ++failures;
        }
        system.StopAll();
    }
    std::cout << count - 2 << " banks, " << events.size() << " events, " << played << " played, " << audible << " audible, " << failures << " failures\n";
    return failures != 0;
}
