#include "OpenFmod/Audio/Graph.hpp"
#include "OpenFmod/Audio/Dynamics/SignalTap.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <variant>
namespace OpenFmod::Audio {
struct Graph::Bus {
    using Processor = std::variant<std::shared_ptr<IAudioProcessor>, std::shared_ptr<IAudioTransform>, std::shared_ptr<Send>>;
    Bus(std::uint32_t rate, std::uint64_t parent, Bus* parentBus, SpeakerMode layout, Mixer::Access access) : parent(parent), parentBus(parentBus), mixer(rate, layout, access), layout(layout) {}
    std::uint64_t parent;
    Bus* parentBus;
    Bus* child{};
    Bus* sibling{};
    // Preorder keeps every parent ahead of its inheriting children.
    Bus* nextInBranch(Bus* root) {
        if (child) return child;
        for (auto* p = this; p != root; p = p->parentBus)
            if (p->sibling) return p->sibling;
        return nullptr;
    }
    bool isSilenced() const {
        for (const auto* bus = this; bus; bus = bus->parentBus)
            if (bus->silenced) return true;
        return false;
    }
    // No voice here reaches anything: a fader on the way is shut, and nothing
    // before it takes a copy or remembers what passed.
    bool unheard() const {
        if (isSilenced()) return true;
        for (const auto* bus = this; bus; bus = bus->parentBus) {
            const auto passes = [](const std::vector<Processor>& chain) {
                for (const auto& item : chain) {
                    if (const auto send = std::get_if<std::shared_ptr<Send>>(&item)) { if ((*send)->Gain || (*send)->Level) return false; }
                    else if (const auto transform = std::get_if<std::shared_ptr<IAudioTransform>>(&item)) { if ((*transform)->Remembers()) return false; }
                    else return false;
                }
                return true;
            };
            if (!passes(bus->before)) return false;
            if (bus->gain == 0 && !bus->ramp) return true;
            if (!passes(bus->after)) return false;
        }
        return false;
    }
    // Whether silence need not pass the chains: nothing of them outlasts it.
    // Filters do until they have come to rest.
    bool forgets() const { return !remembers || (settles && quiet >= 1024); }
    // Lets the changes of its effects pass that silence was kept from.
    void catchUp() {
        for (auto* chain : {&before, &after}) for (auto& item : *chain)
            if (const auto transform = std::get_if<std::shared_ptr<IAudioTransform>>(&item)) (*transform)->Skip(static_cast<std::size_t>(skipped));
        skipped = 0;
    }
    bool remembers{};
    bool settles{true};
    std::uint64_t skipped{};
    // Neither it nor anything that leads into it makes a sound. It is left out
    // of the work until that changes, and then makes up for the time.
    bool asleep{};
    std::uint64_t asleepSince{};
    bool fed{};
    Mixer mixer;
    SpeakerMode layout;
    std::optional<MixMatrix> routing;
    SpeakerMode routedLayout{SpeakerMode::Stereo};
    std::vector<float> scratch;
    std::vector<float> arriving;
    std::size_t arrivalStart{};
    // A gain that changes while the bus sounds takes 64 frames to arrive, a
    // straight line that starts at the old one, as measured with FMOD 2.1.7.
    void setGain(float value) {
        if (gain == value) return;
        gain = value;
        if (!heard || paused) return settleGain();
        ramp = 64;
        increment = (gain - currentGain) / static_cast<float>(ramp);
    }
    void settleGain() {
        currentGain = gain;
        ramp = 0;
    }
    void applyGain(std::size_t channels) {
        auto* value = buffer.data();
        auto* const end = value + buffer.size();
        for (; ramp && value != end; value += channels) {
            for (std::size_t channel = 0; channel < channels; ++channel) value[channel] *= currentGain;
            currentGain = --ramp ? currentGain + increment : gain;
        }
        if (gain != 1) for (; value != end; ++value) *value *= gain;
    }
    float gain{1};
    float currentGain{1};
    float increment{};
    std::uint32_t ramp{};
    bool heard{};
    bool hasSignal{};
    bool paused{};
    bool silenced{};
    bool processed{};
    // Frames since anything came in or out, counted with voice limits only.
    std::size_t quiet{};
    std::uint32_t priority{128};
    // For ranking: the level that a voice of gain 1 has at the output.
    float audibility{};
    bool blocked{};
    float pitch{1};
    float effectivePitch{1};
    float pendingPitch{1};
    std::vector<float> buffer;
    std::vector<Processor> before;
    std::vector<Processor> after;
    std::set<const IAudioTransform*> bypassed;
};
struct Graph::Rank {
    std::uint32_t Priority;
    // Cannot be heard, whatever its rank.
    bool Silent;
    // FMOD compares thousandths. Voices closer than that keep their places.
    std::uint32_t Level;
    bool Heard;
    bool New;
    bool Compressed;
    std::uint64_t Order;
    std::uint64_t Id;
    Bus* Owner;
    bool operator<(const Rank& other) const {
        if (Priority != other.Priority) return Priority < other.Priority;
        if (Level != other.Level) return Level > other.Level;
        if (Heard != other.Heard) return Heard;
        return Order < other.Order;
    }
};
Graph::Graph(std::uint32_t sampleRate, Mixer::Access access) : sampleRate(sampleRate), access(access) {
    order.push_back(buses.emplace(0, std::make_unique<Bus>(sampleRate, 0, nullptr, SpeakerMode::Stereo, access)).first->second.get());
    order.back()->mixer.unranked = &unranked;
    order.back()->mixer.clock = &clock;
}
Graph::~Graph() = default;
void Graph::wake(Bus& bus) {
    if (!bus.asleep) return;
    bus.asleep = false;
    bus.skipped += clock - bus.asleepSince;
    bus.mixer.wake();
}
void Graph::refreshAwake() {
    if (!awakeStale) return;
    awakeStale = false;
    for (auto* bus : order) bus->fed = false;
    for (const auto* bus : order) for (const auto* chain : {&bus->before, &bus->after}) for (const auto& item : *chain)
        if (const auto send = std::get_if<std::shared_ptr<Send>>(&item)) {
            const auto target = buses.find((*send)->Destination);
            if (target != buses.end()) target->second->fed = true;
        }
    awake.clear();
    // Children come first and keep their parents awake.
    for (auto* bus : order) {
        const bool idle = ranks && bus->parentBus && !bus->paused && !bus->fed && bus->arriving.empty() && bus->forgets() && bus->mixer.isIdle();
        if (!idle) {
            wake(*bus);
            awake.push_back(bus);
            if (bus->parentBus) bus->parentBus->fed = true;
        } else if (!bus->asleep) {
            bus->asleep = true;
            bus->asleepSince = clock;
            bus->hasSignal = bus->heard = false;
            bus->settleGain();
            bus->mixer.sleep();
        }
    }
}
void Graph::SetPaused(std::uint64_t id, bool paused) {
    auto& bus = requireBus(id);
    if (bus.paused == paused) return;
    rankDelay = 0;
    awakeStale = true;
    wake(bus);
    bus.paused = paused;
}
void Graph::SetSilent(std::uint64_t id, bool silent) {
    auto& bus = requireBus(id);
    if (bus.silenced != silent) rankDelay = 0;
    bus.silenced = silent;
}
void Graph::SetVoiceLimits(const VoiceLimits& value) {
    if (!std::isfinite(value.Silence) || value.Silence < 0) throw FormatError("Invalid voice silence level");
    limits = value;
    ranks = limits.Audible != VoiceLimits::Unlimited || limits.Total != VoiceLimits::Unlimited || limits.Silence > 0 || limits.Compressed != VoiceLimits::Unlimited;
    rankDelay = 0;
    awakeStale = true;
    if (ranks) return;
    for (auto& entry : buses) {
        auto& mixer = entry.second->mixer;
        const auto lock = mixer.lockAccess();
        for (auto& voice : mixer.voices) voice.second.SetHeard(true);
        mixer.dormant = false;
    }
}
void Graph::SetPriority(std::uint64_t bus, std::uint32_t priority) {
    if (priority > 256) throw FormatError("Invalid voice priority");
    requireBus(bus).priority = priority;
}
VoiceCount Graph::CountVoices(std::uint64_t id) const {
    const auto& bus = requireBus(id);
    const auto lock = bus.mixer.lockAccess();
    VoiceCount result;
    if (bus.mixer.voices.empty()) return result;
    const bool open = !bus.paused && !bus.isSilenced();
    for (const auto& voice : bus.mixer.voices) if (bus.mixer.isLive(voice.second)) {
        ++result.Total;
        result.Audible += open && voice.second.IsHeard();
    }
    return result;
}
VoiceCount Graph::CountVoices() const {
    VoiceCount result;
    for (const auto& entry : buses) {
        const auto count = CountVoices(entry.first);
        result.Total += count.Total;
        result.Audible += count.Audible;
    }
    return result;
}
// The rules of FMOD 2.01.07 and 2.02.33, measured one channel at a time:
// priority first, then the level at the output, then who is heard already,
// then age. New voices are placed at once, the others once per mix block.
void Graph::rankVoices(std::size_t frames) {
    if (!ranks) return;
    if (!unranked.exchange(false, std::memory_order_relaxed) && rankDelay) {
        rankDelay -= std::min(rankDelay, frames);
        return;
    }
    awakeStale = true;
    if (!rankDelay) rankDelay = sendDelay;
    rankDelay -= std::min(rankDelay, frames);
    // Parents come after their children in the order of processing.
    for (auto current = order.rbegin(); current != order.rend(); ++current) {
        auto& bus = **current;
        const auto* parent = bus.parentBus;
        bus.blocked = bus.paused || bus.silenced || (parent && parent->blocked);
        float level = 1;
        float sent = 0;
        // What the sends carry adds up with the direct way. A return that is
        // still to come in this walk counts as it was in the last.
        const auto follow = [&](const std::vector<Bus::Processor>& chain) {
            for (const auto& item : chain) {
                if (const auto transform = std::get_if<std::shared_ptr<IAudioTransform>>(&item)) level *= (*transform)->Audibility();
                else if (const auto send = std::get_if<std::shared_ptr<Send>>(&item); send && (*send)->Gain) {
                    const auto target = buses.find((*send)->Destination);
                    if (target != buses.end() && !target->second->blocked) sent += level * (*send)->Gain * target->second->audibility;
                }
            }
        };
        follow(bus.before);
        level *= bus.gain;
        follow(bus.after);
        bus.audibility = std::min(level * (parent ? parent->audibility : 1) + sent, 1e6f);
    }
    ++rankings;
    ranking.clear();
    for (auto& entry : buses) {
        auto& bus = *entry.second;
        const auto lock = bus.mixer.lockAccess();
        bus.mixer.settle();
        for (auto& [id, voice] : bus.mixer.voices) {
            const bool isNew = !voice.begun;
            if (!voice.order) voice.order = nextOrder++;
            const auto level = bus.blocked ? 0 : bus.audibility * bus.mixer.gain * voice.settings.Gain;
            const bool silent = bus.blocked || (bus.priority && !(level > limits.Silence));
            ranking.push_back({bus.priority, silent,
                static_cast<std::uint32_t>(std::clamp(level * 1000, 0.f, 4e9f)), !isNew && voice.heard, isNew, voice.settings.Compressed, voice.order, id, &bus});
        }
    }
    if (ranking.size() > limits.Total) endLeastImportant();
    const auto silent = std::partition(ranking.begin(), ranking.end(), [](const Rank& item) { return !item.Silent; });
    auto places = std::min(static_cast<std::size_t>(silent - ranking.begin()), limits.Audible);
    const auto compressed = [](const Rank& item) { return item.Compressed; };
    if (static_cast<std::size_t>(std::count_if(ranking.begin(), silent, compressed)) > limits.Compressed) {
        // In order of rank each takes its place, as long as there are decoders.
        std::sort(ranking.begin(), silent);
        std::size_t taken = 0, decoders = 0;
        for (auto item = ranking.begin(); item != silent && taken < places; ++item) {
            if (item->Compressed && decoders == limits.Compressed) continue;
            decoders += item->Compressed;
            std::swap(ranking[taken++], *item);
        }
        places = taken;
    } else if (places) std::nth_element(ranking.begin(), ranking.begin() + static_cast<std::ptrdiff_t>(places - 1), silent);
    for (std::size_t index = 0; index < ranking.size(); ++index) {
        const auto& item = ranking[index];
        const bool heard = index < places;
        auto& mixer = item.Owner->mixer;
        const auto lock = mixer.lockAccess();
        // Another thread may have stopped it meanwhile.
        const auto found = mixer.voices.find(item.Id);
        if (found == mixer.voices.end()) continue;
        auto& voice = found->second;
        // The first sound of a voice needs no ramp besides its own.
        if (item.New && !item.Owner->paused) voice.heardLevel = heard ? Voice::heardRamp : 0;
        voice.SetHeard(heard);
        if (heard) mixer.dormant = false;
    }
}
// Each new voice in turn takes the place of the least important that is there,
// even of one that is more important than itself.
void Graph::endLeastImportant() {
    std::sort(ranking.begin(), ranking.end(), [](const Rank& a, const Rank& b) { return a.Order < b.Order; });
    // Voices older than the limit itself have no newcomer to answer for.
    kept.clear();
    const auto end = [](const Rank& item) {
        const auto lock = item.Owner->mixer.lockAccess();
        item.Owner->mixer.voices.erase(item.Id);
    };
    for (const auto& item : ranking) {
        while (!kept.empty() && kept.size() >= limits.Total) {
            const auto victim = std::max_element(kept.begin(), kept.end());
            end(*victim);
            kept.erase(victim);
        }
        if (limits.Total) kept.push_back(item);
        else end(item);
    }
    ranking.swap(kept);
}
Graph::Bus& Graph::requireBus(std::uint64_t id) {
    const auto found = buses.find(id);
    if (found == buses.end()) throw FormatError("Unknown audio bus");
    return *found->second;
}
const Graph::Bus& Graph::requireBus(std::uint64_t id) const {
    const auto found = buses.find(id);
    if (found == buses.end()) throw FormatError("Unknown audio bus");
    return *found->second;
}
std::uint64_t Graph::AddBus(std::uint64_t parent, SpeakerMode layout) {
    auto& parentBus = requireBus(parent);
    if (!nextId) throw FormatError("Audio bus identifier overflow");
    const auto id = nextId++;
    auto& node = *buses.emplace(id, std::make_unique<Bus>(sampleRate, parent, &parentBus, layout, access)).first->second;
    node.effectivePitch = parentBus.effectivePitch;
    node.mixer.SetPitch(node.effectivePitch);
    node.mixer.unranked = &unranked;
    node.mixer.clock = &clock;
    awakeStale = true;
    order.insert(order.begin(), &node);
    node.sibling = parentBus.child;
    parentBus.child = &node;
    return id;
}
void Graph::RemoveBus(std::uint64_t bus) {
    const auto* node = &requireBus(bus);
    if (!bus) throw FormatError("Cannot remove the output bus");
    if (node->child) throw FormatError("Cannot remove a bus with children");
    for (const auto& edge : dependencies) {
        if (edge.first == bus || edge.second == bus) throw FormatError("Cannot remove a bus with processing dependencies");
    }
    order.erase(std::find(order.begin(), order.end(), node));
    awakeStale = true;
    auto** link = &node->parentBus->child;
    while (*link != node) link = &(*link)->sibling;
    *link = node->sibling;
    buses.erase(bus);
}
std::vector<Graph::Bus*> Graph::resolveOrder(const std::set<std::pair<std::uint64_t, std::uint64_t>>& requested) const {
    auto edges = requested;
    for (const auto& entry : buses) {
        if (entry.first) edges.emplace(entry.first, entry.second->parent);
    }
    std::map<std::uint64_t, std::size_t> waiting;
    for (const auto& entry : buses) waiting.emplace(entry.first, 0);
    for (const auto& edge : edges) ++waiting.at(edge.second);
    std::set<std::uint64_t, std::greater<std::uint64_t>> ready;
    for (const auto& entry : waiting) if (!entry.second) ready.insert(entry.first);
    std::vector<Bus*> result;
    result.reserve(buses.size());
    while (!ready.empty()) {
        const auto current = *ready.begin();
        ready.erase(ready.begin());
        result.push_back(buses.at(current).get());
        for (auto edge = edges.lower_bound({current, 0}); edge != edges.end() && edge->first == current; ++edge) {
            if (--waiting.at(edge->second) == 0) ready.insert(edge->second);
        }
    }
    if (result.size() != buses.size()) throw FormatError("Cyclic audio processing dependency");
    return result;
}
void Graph::AddDependency(std::uint64_t source, std::uint64_t consumer) {
    const auto* sourceBus = &requireBus(source);
    const auto* consumerBus = &requireBus(consumer);
    const auto first = std::find_if(order.begin(), order.end(), [&](const auto* node) {
        return node == sourceBus || node == consumerBus;
    });
    if (source != consumer && first != order.end() && *first == sourceBus) {
        if (!dependencies.emplace(source, consumer).second) throw FormatError("Duplicate audio dependency");
        return;
    }
    auto updated = dependencies;
    if (!updated.emplace(source, consumer).second) throw FormatError("Duplicate audio dependency");
    auto updatedOrder = resolveOrder(updated);
    dependencies = std::move(updated);
    order = std::move(updatedOrder);
    awakeStale = true;
}
void Graph::AddDependencies(const std::set<std::pair<std::uint64_t, std::uint64_t>>& edges) {
    if (edges.empty()) return;
    if (edges.size() == 1) {
        AddDependency(edges.begin()->first, edges.begin()->second);
        return;
    }
    auto updated = dependencies;
    for (const auto& edge : edges) {
        requireBus(edge.first);
        requireBus(edge.second);
        if (!updated.insert(edge).second) throw FormatError("Duplicate audio dependency");
    }
    auto updatedOrder = resolveOrder(updated);
    dependencies = std::move(updated);
    order = std::move(updatedOrder);
    awakeStale = true;
}
void Graph::RemoveDependency(std::uint64_t source, std::uint64_t consumer) {
    auto updated = dependencies;
    if (!updated.erase({source, consumer})) throw FormatError("Unknown audio dependency");
    auto updatedOrder = resolveOrder(updated);
    dependencies = std::move(updated);
    order = std::move(updatedOrder);
    awakeStale = true;
}
void Graph::RemoveDependencies(const std::set<std::pair<std::uint64_t, std::uint64_t>>& edges) {
    if (edges.empty()) return;
    if (edges.size() == 1) {
        RemoveDependency(edges.begin()->first, edges.begin()->second);
        return;
    }
    auto updated = dependencies;
    for (const auto& edge : edges)
        if (!updated.erase(edge)) throw FormatError("Unknown audio dependency");
    auto updatedOrder = resolveOrder(updated);
    dependencies = std::move(updated);
    order = std::move(updatedOrder);
    awakeStale = true;
}
Mixer& Graph::GetMixer(std::uint64_t bus) { return requireBus(bus).mixer; }
bool Graph::HasVoices(std::uint64_t bus) const {
    const auto& mixer = requireBus(bus).mixer;
    const auto lock = mixer.lockAccess();
    return !mixer.voices.empty();
}
void Graph::Send::Add(const float* input, float* output, std::size_t frames, std::size_t outputChannels) {
    const auto inputChannels = Matrix->GetInputChannels();
    for (; Ramp && frames; --frames, input += inputChannels, output += outputChannels) {
        Matrix->Add(input, output, 1, Level);
        Level = --Ramp ? Level + Step : Goal;
    }
    if (frames && Level) Matrix->Add(input, output, frames, Level);
}
void Graph::SetGain(std::uint64_t bus, float gain) {
    if (!std::isfinite(gain) || gain < 0) throw FormatError("Invalid audio bus gain");
    requireBus(bus).setGain(gain);
}
void Graph::SetSendDelay(std::size_t frames) { sendDelay = frames; }
std::size_t Graph::GetSendDelay() const { return sendDelay; }
void Graph::AddSend(std::uint64_t bus, ProcessingStage stage, std::shared_ptr<Send> send) {
    if (!send || (stage != ProcessingStage::BeforeFader && stage != ProcessingStage::AfterFader))
        throw FormatError("Invalid audio bus send");
    auto& node = requireBus(bus);
    auto& chain = stage == ProcessingStage::BeforeFader ? node.before : node.after;
    chain.emplace_back(std::move(send));
    awakeStale = true;
}
void Graph::AddProcessor(std::uint64_t bus, ProcessingStage stage, std::shared_ptr<IAudioProcessor> processor) {
    if (!processor) throw FormatError("Missing audio processor");
    if (stage != ProcessingStage::BeforeFader && stage != ProcessingStage::AfterFader) {
        throw FormatError("Invalid audio processing stage");
    }
    auto& node = requireBus(bus);
    auto& chain = stage == ProcessingStage::BeforeFader ? node.before : node.after;
    chain.push_back(std::move(processor));
    node.remembers = true;
    node.settles = false;
    awakeStale = true;
}
void Graph::AddTransform(std::uint64_t bus, ProcessingStage stage, std::shared_ptr<IAudioTransform> processor) {
    if (!processor) throw FormatError("Missing audio transform");
    if (stage != ProcessingStage::BeforeFader && stage != ProcessingStage::AfterFader) throw FormatError("Invalid audio processing stage");
    auto& node = requireBus(bus);
    auto& chain = stage == ProcessingStage::BeforeFader ? node.before : node.after;
    node.remembers = node.remembers || processor->Remembers();
    node.settles = node.settles && processor->Settles();
    awakeStale = true;
    chain.push_back(std::move(processor));
}
void Graph::SetPitch(std::uint64_t bus, float pitch) {
    auto& target = requireBus(bus);
    if (!std::isfinite(pitch) || pitch <= 0) throw FormatError("Invalid audio bus pitch");
    if (target.pitch == pitch) return;
    if (!target.child) {
        const auto value = pitch * (target.parentBus ? target.parentBus->effectivePitch : 1);
        if (!std::isfinite(value) || value <= 0) throw FormatError("Audio bus pitch overflow");
        target.mixer.SetPitch(value);
        target.pitch = pitch;
        target.effectivePitch = target.pendingPitch = value;
        return;
    }
    // Validate the entire affected branch before changing any mixer.
    for (auto* node = &target; node; node = node->nextInBranch(&target)) {
        const auto value = node == &target
            ? pitch * (target.parentBus ? target.parentBus->effectivePitch : 1)
            : node->pitch * node->parentBus->pendingPitch;
        if (!std::isfinite(value) || value <= 0) throw FormatError("Audio bus pitch overflow");
        node->pendingPitch = value;
    }
    target.pitch = pitch;
    for (auto* current = &target; current; current = current->nextInBranch(&target)) {
        auto& node = *current;
        if (node.effectivePitch == node.pendingPitch) continue;
        node.effectivePitch = node.pendingPitch;
        node.mixer.SetPitch(node.effectivePitch);
    }
}
void Graph::Render(float* stereo, std::size_t frames) {
    if (frames > std::numeric_limits<std::size_t>::max() / 8 || (frames && !stereo)) {
        throw FormatError("Invalid audio graph output buffer");
    }
    if (!frames) {
        for (auto& [id, bus] : buses) {
            if (!bus->paused) bus->mixer.Render(nullptr, 0);
            static_cast<void>(id);
        }
        return;
    }
    rankVoices(frames);
    refreshAwake();
    clock += frames;
    for (auto* current : awake) {
        auto& node = *current;
        node.processed = false;
        if (node.paused) { node.hasSignal = false; continue; }
        node.buffer.resize(frames * SpeakerChannels(node.layout));
        node.hasSignal = !node.mixer.rest(frames) && node.mixer.render(node.buffer.data(), frames, node.unheard(), false, RenderError);
        if (!node.arriving.empty()) {
            const bool silenced = node.isSilenced();
            if (!node.hasSignal && !silenced) std::fill(node.buffer.begin(), node.buffer.end(), 0.f);
            const auto used = std::min(node.buffer.size(), node.arriving.size());
            if (!silenced) {
                for (std::size_t sample = 0; sample < used; ++sample) node.buffer[sample] += node.arriving[sample];
                node.hasSignal = true;
            }
            node.arriving.erase(node.arriving.begin(), node.arriving.begin() + used);
        }
        // All sends of this block mix into the same frame range without
        // overlapping samples still queued from earlier blocks.
        node.arrivalStart = std::max(node.arriving.size(),
            (std::max(sendDelay, frames) - frames) * SpeakerChannels(node.layout));
    }
    const auto silenceTaps = [frames](const std::vector<Bus::Processor>& chain) {
        for (const auto& processor : chain) {
            if (const auto stereoProcessor = std::get_if<std::shared_ptr<IAudioProcessor>>(&processor)) {
                if (auto* tap = dynamic_cast<SignalTap*>(stereoProcessor->get())) tap->Silence(frames);
            } else if (const auto transform = std::get_if<std::shared_ptr<IAudioTransform>>(&processor)) {
                if (auto* tap = dynamic_cast<SignalTap*>(transform->get())) tap->Silence(frames);
            }
        }
    };
    for (auto* bus : awake) {
        auto& node = *bus;
        node.processed = true;
        const bool arrived = node.hasSignal;
        if (arrived) node.quiet = 0;
        else if (ranks && !node.paused && node.forgets()) {
            node.skipped += frames;
            node.heard = false;
            node.settleGain();
            continue;
        }
        if (node.paused || node.isSilenced()) {
            silenceTaps(node.before);
            silenceTaps(node.after);
            node.hasSignal = false;
            if (!node.paused) {
                node.heard = false;
                node.settleGain();
            }
            continue;
        }
        const bool sounded = node.heard;
        node.heard = node.hasSignal || !node.before.empty() || !node.after.empty();
        if (!node.heard) {
            node.settleGain();
            continue;
        }
        if (node.skipped) node.catchUp();
        if (!node.hasSignal) {
            std::fill(node.buffer.begin(), node.buffer.end(), 0.0f);
            node.hasSignal = true;
        }
        auto layout = node.layout;
        auto process = [&](const auto& chain) {
            for (const auto& processor : chain) {
                if (const auto route = std::get_if<std::shared_ptr<Send>>(&processor)) {
                    auto& send = **route;
                    if (!sounded) {
                        send.Level = send.Goal = send.Gain;
                        send.Ramp = 0;
                    } else if (send.Goal != send.Gain) {
                        send.Goal = send.Gain;
                        send.Ramp = 64;
                        send.Step = (send.Goal - send.Level) / static_cast<float>(send.Ramp);
                    }
                    if (!send.Level && !send.Ramp) continue;
                    auto& destination = requireBus(send.Destination);
                    if (destination.paused || destination.isSilenced()) continue;
                    if (!send.Matrix || send.InputLayout != layout) {
                        send.Matrix.emplace(layout, destination.layout);
                        send.InputLayout = layout;
                    }
                    // A return routed back to an already-processed bus forms a
                    // feedback loop. Its input is deferred in any case.
                    if (sendDelay || destination.processed) {
                        const auto offset = destination.arrivalStart;
                        const auto end = offset + frames * SpeakerChannels(destination.layout);
                        if (destination.arriving.size() < end) destination.arriving.resize(end);
                        send.Add(node.buffer.data(), destination.arriving.data() + offset, frames, SpeakerChannels(destination.layout));
                    } else {
                        if (!destination.hasSignal) {
                            std::fill(destination.buffer.begin(), destination.buffer.end(), 0.0f);
                            destination.hasSignal = true;
                        }
                        send.Add(node.buffer.data(), destination.buffer.data(), frames, SpeakerChannels(destination.layout));
                    }
                } else if (const auto stereoProcessor = std::get_if<std::shared_ptr<IAudioProcessor>>(&processor)) {
                    if (layout != SpeakerMode::Stereo) throw FormatError("Stereo processor received a different channel layout");
                    (*stereoProcessor)->Process(node.buffer.data(), frames);
                } else {
                    const auto& transform = std::get<std::shared_ptr<IAudioTransform>>(processor);
                    if (node.bypassed.count(transform.get())) continue;
                    try {
                        const auto outputLayout = transform->GetOutputLayout(layout);
                        node.scratch.resize(frames * SpeakerChannels(outputLayout));
                        transform->Process(node.buffer.data(), node.scratch.data(), frames, layout);
                        node.buffer.swap(node.scratch);
                        layout = outputLayout;
                    } catch (const FormatError& error) {
                        if (!RenderError) throw;
                        node.bypassed.insert(transform.get());
                        RenderError(error.what());
                    }
                }
            }
        };
        const auto loud = [](const std::vector<float>& signal) {
            return std::any_of(signal.begin(), signal.end(), [](float value) { return std::abs(value) > 1e-6f; });
        };
        process(node.before);
        bool ringing = arrived || !ranks || loud(node.buffer);
        node.applyGain(SpeakerChannels(layout));
        process(node.after);
        ringing = ringing || loud(node.buffer);
        node.quiet = ringing ? 0 : node.quiet + frames;
        for (const auto value : node.buffer) {
            if (!std::isfinite(value)) throw FormatError("Nonfinite audio graph output");
        }
        if (node.parentBus) {
            auto& parent = *node.parentBus;
            if (parent.paused || parent.isSilenced()) continue;
            if (!parent.hasSignal) {
                std::fill(parent.buffer.begin(), parent.buffer.end(), 0.0f);
                parent.hasSignal = true;
            }
            if (!node.routing || node.routedLayout != layout) {
                node.routing.emplace(layout, parent.layout);
                node.routedLayout = layout;
            }
            node.routing->Add(node.buffer.data(), parent.buffer.data(), frames);
        } else if (layout != SpeakerMode::Stereo) {
            node.scratch.assign(frames * 2, 0);
            if (!node.routing || node.routedLayout != layout) {
                node.routing.emplace(layout, SpeakerMode::Stereo);
                node.routedLayout = layout;
            }
            node.routing->Add(node.buffer.data(), node.scratch.data(), frames);
            node.buffer.swap(node.scratch);
        }
    }
    const auto& output = requireBus(0);
    if (output.hasSignal) std::copy(output.buffer.begin(), output.buffer.end(), stereo);
    else std::fill_n(stereo, frames * 2, 0.0f);
}
std::optional<std::uint64_t> Graph::PruneAndGetNextEnd() {
    refreshAwake();
    std::optional<std::uint64_t> result;
    for (auto* bus : awake) {
        if (bus->paused) continue;
        const auto end = bus->mixer.PruneAndGetNextEnd();
        if (end && (!result || *end < *result)) result = end;
    }
    return result;
}
std::optional<std::uint64_t> Graph::FramesUntilNextEnd(std::uint64_t bus) const { return requireBus(bus).mixer.FramesUntilNextEnd(); }
std::optional<std::uint64_t> Graph::FramesUntilNextEnd() const {
    std::optional<std::uint64_t> result;
    for (const auto& [id, bus] : buses) {
        if (bus->paused) continue;
        const auto end = bus->mixer.FramesUntilNextEnd();
        if (end && (!result || *end < *result)) result = end;
        static_cast<void>(id);
    }
    return result;
}
}
