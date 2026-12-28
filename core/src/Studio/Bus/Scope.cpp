#include "OpenFmod/Studio/Bus/Graph.hpp"
#include "OpenFmod/Studio/Runtime/System.hpp"
#include <algorithm>
#include <chrono>
namespace OpenFmod::Studio {
std::uint64_t BusGraph::CreateScope(const Event& event, std::uint64_t parentScope, std::optional<Bank::Guid> input, EventCreationProfile* profile) {
    if (!nextScope) throw FormatError("Bus scope identifier overflow");
    if (parentScope && !scopes.count(parentScope)) throw FormatError("Unknown parent bus scope");
    Refresh();
    const auto id = nextScope++;
    Scope scope{event.MasterBus, input.value_or(event.InputBus), {event.MasterBus}, parentScope, {}, {}, event.Priority};
    scope.Local.insert(event.Groups.begin(), event.Groups.end());
    scopes.emplace(id, std::move(scope));
    try {
        using Clock = std::chrono::steady_clock;
        const auto started = profile ? Clock::now() : Clock::time_point{};
        resolve(event.MasterBus, id, profile);
        for (const auto& group : event.Groups) resolve(group, id, profile);
        const auto resolved = profile ? Clock::now() : Clock::time_point{};
        connect();
        if (profile) {
            profile->ResolveBusesMicroseconds = std::chrono::duration_cast<std::chrono::microseconds>(resolved - started).count();
            profile->ConnectBusesMicroseconds = std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - resolved).count();
        }
    } catch (...) {
        RemoveScope(id);
        throw;
    }
    return id;
}
void BusGraph::SetPaused(std::uint64_t scope, bool paused) {
    for (auto node = nodes.lower_bound({scope, {}}); node != nodes.end() && node->first.first == scope; ++node)
        graph.SetPaused(node->second.AudioId, paused);
}
Audio::VoiceCount BusGraph::CountVoices(std::uint64_t scope) const {
    Audio::VoiceCount result;
    for (auto node = nodes.lower_bound({scope, {}}); node != nodes.end() && node->first.first == scope; ++node) {
        const auto count = graph.CountVoices(node->second.AudioId);
        result.Total += count.Total;
        result.Audible += count.Audible;
    }
    return result;
}
std::optional<std::uint64_t> BusGraph::FramesUntilNextEnd(std::uint64_t scope) const {
    std::optional<std::uint64_t> result;
    for (auto node = nodes.lower_bound({scope, {}}); node != nodes.end() && node->first.first == scope; ++node) {
        const auto end = graph.FramesUntilNextEnd(node->second.AudioId);
        if (end && (!result || *end < *result)) result = end;
    }
    return result;
}
void BusGraph::SetSilent(std::uint64_t scope, bool silent) {
    for (auto node = nodes.lower_bound({scope, {}}); node != nodes.end() && node->first.first == scope; ++node)
        graph.SetSilent(node->second.AudioId, silent);
}
void BusGraph::RemoveScope(std::uint64_t scope) {
    if (!scopes.count(scope)) throw FormatError("Unknown bus scope");
    for (const auto& [id, child] : scopes) {
        if (child.Parent == scope) throw FormatError("Cannot remove a bus scope with nested events");
        static_cast<void>(id);
    }
    NodeRemoval removed;
    for (auto node = nodes.lower_bound({scope, {}}); node != nodes.end() && node->first.first == scope; ++node)
        removed.emplace(node->second.AudioId, node->first);
    removeNodes(removed);
    scopes.erase(scope);
    prune();
    connectionsDirty = true;
}
bool BusGraph::OwnsOutput(const Bank::Guid& bank) const {
    // Every event also has a master bus. Only the unscoped master at
    // the root of the live graph owns the shared output.
    for (const auto& [identity, node] : nodes) {
        if (identity.first || node.ParentAudioId || node.Model->Kind != BusKind::Master) continue;
        if (library.GetOwner<Bus>(identity.second)->Id == bank) return true;
    }
    return false;
}
void BusGraph::ClearOutput() {
    if (!scopes.empty()) throw FormatError("Cannot remove mixer output with active event scopes");
    // Cached input buses can belong to other banks. Their routes still
    // depend on this output's mappings, sends and sidechain providers.
    NodeRemoval removed;
    for (const auto& [identity, node] : nodes) removed.emplace(node.AudioId, identity);
    removeNodes(removed);
    SetSnapshots({});
}
void BusGraph::prune() {
    if (std::none_of(nodes.begin(), nodes.end(), [&](const auto& entry) {
        return !entry.first.first && !library.Contains<Bus>(entry.second.Model->Id);
    })) return;
    std::set<std::uint64_t> retained;
    for (const auto& [id, scope] : scopes) {
        retained.insert(scope.External.begin(), scope.External.end());
        static_cast<void>(id);
    }
    for (const auto& [identity, node] : nodes) {
        if (identity.first || library.Contains<Bus>(node.Model->Id) || graph.HasVoices(node.AudioId))
            retained.insert(node.AudioId);
    }
    std::size_t previous;
    do {
        previous = retained.size();
        std::set<Bank::Guid> modulators;
        for (const auto& [identity, node] : nodes) if (retained.count(node.AudioId)) {
            retained.insert(node.ParentAudioId);
            for (const auto& send : node.Sends) retained.insert(send.second.Branch->Destination);
            for (const auto& [id, effect] : node.EffectModels) for (const auto& [property, settings] : effect->Properties) {
                modulators.insert(settings.Modulators.begin(), settings.Modulators.end());
                static_cast<void>(id);
                static_cast<void>(property);
            }
            static_cast<void>(identity);
        }
        for (const auto& edge : connections) if (retained.count(edge.second)) retained.insert(edge.first);
        for (const auto& [identity, node] : nodes) for (const auto& [id, sidechain] : node.Sidechains) {
            for (const auto& follower : sidechain->Followers) if (modulators.count(follower)) retained.insert(node.AudioId);
            static_cast<void>(identity);
            static_cast<void>(id);
        }
    } while (retained.size() != previous);
    NodeRemoval removed;
    for (const auto& [identity, node] : nodes) if (!retained.count(node.AudioId)) removed.emplace(node.AudioId, identity);
    removeNodes(removed);
}
void BusGraph::removeNodes(const NodeRemoval& removed) {
    if (removed.empty()) return;
    modulatedDirty = true;
    std::set<std::pair<std::uint64_t, std::uint64_t>> expired;
    for (const auto& edge : connections)
        if (removed.count(edge.first) || removed.count(edge.second)) expired.insert(edge);
    graph.RemoveDependencies(expired);
    for (const auto& edge : expired) connections.erase(edge);
    for (const auto& [id, identity] : removed) {
        auto& node = nodes.at(identity);
        if (!identity.first && (!node.Effects.empty() || !node.Sidechains.empty())) connectionsDirty = true;
        if (!library.Contains<Bus>(node.Model->Id)) registryRevision.reset();
        for (const auto& [sidechain, model] : node.Sidechains) {
            if (!library.Contains<Sidechain>(sidechain)) registryRevision.reset();
            static_cast<void>(model);
        }
        graph.RemoveBus(id);
        for (auto& [effect, processor] : node.Effects) {
            if (idleEffectCount == 64 || processor.use_count() != 1) continue;
            const auto cached = effectTemplates.find(effect);
            if (cached == effectTemplates.end() || cached->second.Count == cached->second.Idle.size() ||
                node.EffectModels.at(effect) != cached->second.Model) continue;
            cached->second.Idle[cached->second.Count++] = std::move(processor);
            ++idleEffectCount;
        }
        nodes.erase(identity);
    }
}
}
