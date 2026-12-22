#ifndef OPENFMOD_STUDIO_PROJECT_STREAMPOOL_HPP
#define OPENFMOD_STUDIO_PROJECT_STREAMPOOL_HPP
#include "OpenFmod/Audio/VorbisSource.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include <algorithm>
#include <array>
#include <memory>
#include <mutex>

namespace OpenFmod::Studio {
// One pool belongs to one SourceLibrary. Voices started together often read
// the same wave with a few mixer blocks of skew. Share only identical reads
// in the same sequence, so loop boundaries and seeks retain their meaning.
template<class Decoder>
class StreamPool {
    using Sample = std::shared_ptr<const Sound::Sample>;
    using Registry = std::shared_ptr<Sound::Vorbis::SetupRegistry>;
    struct Page {
        std::uint64_t begin{};
        std::size_t requested{}, count{};
        std::array<float, 512 * 2> pcm;
    };
    struct Group {
        Sample sample;
        Registry setup;
        std::unique_ptr<Decoder> decoder;
        std::uint64_t next{};
        using Window = std::array<Page, 4>;
        std::unique_ptr<Window> pages;
        std::mutex lock;
        Group(Sample sample, Registry setup)
            : sample(std::move(sample)), setup(std::move(setup)),
              decoder(std::make_unique<Decoder>(this->sample, this->setup)) {}
    };
    class Cursor final : public Audio::IAudioSource {
        std::shared_ptr<Group> group;
        std::unique_ptr<Decoder> separate;
        std::uint64_t next{}, frame{};
    public:
        explicit Cursor(std::shared_ptr<Group> group) : group(std::move(group)) {}
        Audio::Format GetFormat() const override {
            return separate ? separate->GetFormat() : group->decoder->GetFormat();
        }
        void Seek(std::uint64_t offset) override {
            if (separate) return separate->Seek(offset);
            if (offset > group->sample->Frames) throw FormatError("Audio seek exceeds sample duration");
            frame = offset;
        }
        std::size_t Read(float* output, std::size_t frames) override {
            if (separate) return separate->Read(output, frames);
            if (!frames) return 0;
            {
                std::lock_guard guard(group->lock);
                if (!group->pages) {
                    // No second cursor requested this wave before playback.
                    // A standalone stream needs neither copies nor pages.
                    ++group->next;
                    separate = std::move(group->decoder);
                } else if (frames <= 512 && output) {
                    auto& pages = *group->pages;
                    auto& page = pages[next % pages.size()];
                    const bool leader = group->next == next;
                    if (leader) {
                        group->decoder->Seek(frame);
                        const auto count = group->decoder->Read(output, frames);
                        std::copy_n(output, count * group->sample->Channels, page.pcm.data());
                        page.count = count;
                        page.begin = frame;
                        page.requested = frames;
                        ++group->next;
                    }
                    if (group->next - next <= pages.size() &&
                        page.begin == frame && page.requested == frames) {
                        if (!leader) std::copy_n(page.pcm.data(), page.count * group->sample->Channels, output);
                        ++next;
                        frame += page.count;
                        return page.count;
                    }
                }
            }
            // A paused or independently seeking voice has diverged. Never
            // rewind the other voices' decoder or grow a queue for this one.
            if (!separate) separate = std::make_unique<Decoder>(group->sample, group->setup);
            separate->Seek(frame);
            group.reset();
            return separate->Read(output, frames);
        }
    };
    // Weak slots never pin a bank after playback. Cap PCM at 512 KiB.
    std::array<std::weak_ptr<Group>, 32> groups;
    std::mutex poolLock;
public:
    Registry setup = std::make_shared<Sound::Vorbis::SetupRegistry>();
    std::unique_ptr<Audio::IAudioSource> Create(Sample sample) {
        if (sample->Channels <= 2) {
            std::lock_guard poolGuard(poolLock);
            std::weak_ptr<Group>* vacant{};
            for (auto& slot : groups) {
                if (auto existing = slot.lock()) {
                    if (existing->sample != sample) continue;
                    std::lock_guard guard(existing->lock);
                    if (!existing->next) {
                        if (!existing->pages) existing->pages = std::make_unique<typename Group::Window>();
                        return std::make_unique<Cursor>(existing);
                    }
                } else if (!vacant) vacant = &slot;
            }
            if (vacant) {
                auto group = std::make_shared<Group>(std::move(sample), setup);
                *vacant = group;
                return std::make_unique<Cursor>(std::move(group));
            }
        }
        return std::make_unique<Decoder>(std::move(sample), setup);
    }
};
class VorbisStreams final : public StreamPool<Audio::VorbisSource> {};
}
#endif
