#include "OpenFmod/Studio/Project/Model.hpp"
#include "OpenFmod/Studio/Project/Format.hpp"
#include "OpenFmod/Studio/Effect/Configuration.hpp"
#include <algorithm>
#include <cmath>
#include <set>
namespace OpenFmod::Studio {
namespace {
template<class TVisitor>
void visitCollection(std::string_view bytes, const Bank::Chunk& collection, TVisitor visitor) {
    collection.ValidateCount(bytes);
    for (const auto& child : collection.Children) {
        if (child.Id != "LCNT") visitor(child);
    }
}
template<class TValue>
void insert(std::map<Bank::Guid, TValue>& values, Bank::Guid id, TValue value) {
    if (!values.emplace(id, std::move(value)).second) throw FormatError("Duplicate project object identity");
}
template<class TRead>
auto readPropertyModel(std::string_view bytes, const Bank::Chunk& chunk, std::string_view form, std::string_view body, TRead read) {
    if (chunk.Id != "LIST" || chunk.Form != form || chunk.Children.size() != 2) {
        throw FormatError("Invalid property object container: " + chunk.Form);
    }
    auto value = read(chunk.Require(body).Data(bytes));
    return PropertyModel<decltype(value)>{std::move(value), ReadProperties(bytes, chunk.Require("LIST", "PRPS"))};
}
TimelineResource readTimeline(std::string_view bytes, const Bank::Chunk& chunk) {
    if (chunk.Id != "LIST" || chunk.Form != "TMLN" || chunk.Children.size() != 3) {
        throw FormatError("Invalid timeline container");
    }
    TimelineResource result;
    result.Definition = ReadTimeline(chunk.Require("TLNB").Data(bytes));
    Binary::Reader controllers(chunk.Require("CTRO").Data(bytes));
    result.Controllers = Bank::ReadGuids(controllers);
    controllers.Finish();
    visitCollection(bytes, chunk.Require("LIST", "TRNS"), [&](const auto& transition) {
        result.Transitions.push_back(ReadTransition(bytes, transition));
    });
    return result;
}
}
Project ReadProject(std::string bytes) {
    auto storage = std::make_shared<const std::string>(std::move(bytes));
    const std::string_view data = *storage;
    return ReadProject(std::move(storage), data);
}
Project ReadProject(std::shared_ptr<const void> storage, std::string_view data) {
    Project result;
    result.Storage = std::move(storage);
    result.Structure = Bank::ReadContainer(data);
    const auto& project = result.Structure.Require("LIST", "PROJ");
    Binary::Reader version(result.Structure.Require("FMT ").Data(data));
    result.Version = static_cast<std::uint32_t>(version.Unsigned(4));
    const Format format{result.Version};
    if (!format.IsSupported()) throw FormatError("Unsupported project format version");
    Binary::Reader identity(project.Require("BNKI").Data(data));
    result.Id = Bank::ReadGuid(identity);
    result.Sources = Bank::ReadSources(data, result.Structure);
    const auto strings = project.Require("STDT").Data(data);
    if (!strings.empty()) result.Catalog = Bank::ReadCatalog(strings);
    std::set<std::string> encountered;
    const std::set<std::string> collections{"IBSS", "GBSS", "MBSS", "RBSS", "EVTS", "TLNS", "MODS", "MUIS", "WAIS",
        "SLNS", "EVIS", "PRIS", "CMDS", "BEFX", "SCFX", "SNAS", "VCAS", "PRMS", "PMLS", "CTRS", "CRVS", "MPGS",
        "WAVS", "PRTS", "PEFX", "SEFX", "SPIS", "EFIS", "LWVS", "SSFX"};
    for (const auto& collection : project.Children) {
        if (collection.Id != "LIST") continue;
        if (!collections.count(collection.Form) || !encountered.insert(collection.Form).second) {
            throw FormatError("Unexpected or duplicate project collection: " + collection.Form);
        }
        const auto& form = collection.Form;
        if (form == "WAVS") {
            for (const auto& child : collection.Children) {
                if (child.Id == "LCNT") continue;
                Binary::Reader reader(child.Data(data));
                const auto id = Bank::ReadGuid(reader);
                if (!result.EncodedObjects.emplace(ResourceKey{typeid(Sound::Sample), id}, child.Data(data)).second) throw FormatError("Duplicate wave object identity");
            }
            continue;
        }
        visitCollection(data, collection, [&](const Bank::Chunk& child) {
            const auto store = [&](auto& objects, Bank::Guid id, auto value) {
                insert(objects, id, std::move(value));
                if (!result.EncodedObjects.emplace(ResourceKey{typeid(value), id}, child.Data(data)).second) throw FormatError("Conflicting project object identity");
            };
            if (form == "IBSS" || form == "GBSS" || form == "MBSS" || form == "RBSS" || form == "PRTS") {
                auto value = ReadBus(data, child, !format.HasPorts());
                store(result.Buses, value.Id, std::move(value));
            } else if (form == "EVTS") {
                auto value = readPropertyModel(data, child, "EVNT", "EVTB", [&](std::string_view body) {
                    return ReadEvent(body, !format.HasEventDistances());
                });
                store(result.Events, value.Definition.Id, std::move(value));
            } else if (form == "MODS") {
                auto value = readPropertyModel(data, child, "MODU", "MODB", [&](std::string_view body) {
                    return ReadModulation(body, format.HasModulationClock());
                });
                store(result.Modulators, value.Definition.Id, std::move(value));
            } else if (form == "TLNS") {
                auto value = readTimeline(data, child);
                store(result.Timelines, value.Definition.Id, std::move(value));
            } else if (form == "SPIS" || form == "MUIS" || form == "WAIS" || form == "SLNS" || form == "EVIS" || form == "PRIS" || form == "CMDS") {
                auto value = ReadInstrument(data, child);
                store(result.Instruments, value.Definition.Id, std::move(value));
            } else if (form == "BEFX" || form == "PEFX") {
                auto value = ReadEffect(data, child, format.HasEffectLevels());
                if (value.Plugin.empty() != (form == "BEFX")) throw FormatError("Effect in the wrong collection");
                if (!format.HasEventDistances() && value.Type == 27) {
                    if (value.Parameters.size() != 22) throw FormatError("Invalid legacy panner");
                    // Older versions store attenuation on the panner itself. Supply
                    // the later range and override slots so updates keep it.
                    value.Parameters.emplace_back(std::string{});
                    value.Parameters.emplace_back(true);
                }
                store(result.Effects, value.Id, std::move(value));
            } else if (form == "SEFX") {
                auto value = ReadSend(data, child, format.HasEffectLevels());
                store(result.Sends, value.Id, std::move(value));
            } else if (form == "SCFX") {
                Sidechain value;
                if (!format.HasSidechainLevel()) {
                    if (child.Id != "SCEF") throw FormatError("Invalid legacy sidechain");
                    Binary::Reader reader(child.Data(data));
                    value.Id = Bank::ReadGuid(reader);
                    value.LegacyFlag = reader.Boolean();
                    value.Effects = Bank::ReadGuids(reader);
                    value.Followers = Bank::ReadGuids(reader);
                    reader.Finish();
                } else value = ReadSidechain(data, child, format.HasEffectLevels());
                store(result.Sidechains, value.Id, std::move(value));
            } else if (form == "SNAS") {
                auto value = ReadSnapshot(data, child);
                store(result.Snapshots, value.Id, std::move(value));
            } else if (form == "VCAS") {
                auto value = ReadVolumeControl(data, child);
                store(result.VolumeControls, value.Id, std::move(value));
            } else if (form == "PRMS") {
                auto value = ReadParameter(data, child, result.Version);
                store(result.Parameters, value.Id, std::move(value));
            } else if (form == "PMLS") {
                auto value = ReadParameterLayout(data, child);
                store(result.ParameterLayouts, value.Id, std::move(value));
            } else if (form == "CTRS") {
                if (child.Id != "CTRL") throw FormatError("Invalid project controller");
                auto value = ReadController(child.Data(data));
                store(result.Controllers, value.Id, std::move(value));
            } else if (form == "CRVS") {
                if (child.Id != "CURV") throw FormatError("Invalid project curve");
                auto value = ReadCurve(child.Data(data));
                const auto id = value.GetId();
                store(result.Curves, id, std::move(value));
            } else if (form == "MPGS") {
                if (child.Id != "MAP ") throw FormatError("Invalid project mapping");
                auto value = ReadMapping(child.Data(data));
                const auto id = value.GetId();
                store(result.Mappings, id, std::move(value));
            } else if (form == "LWVS") {
                if (child.Id != "LWAV") throw FormatError("Invalid loose wave");
                Binary::Reader reader(child.Data(data));
                const auto id = Bank::ReadGuid(reader);
                Binary::Reader fields(reader.Read(static_cast<std::size_t>(reader.Unsigned(2))));
                reader.Finish();
                LooseWave value;
                value.Path = std::string(fields.Read(fields.Compact()));
                value.Mode = static_cast<std::uint32_t>(fields.Unsigned(4));
                value.Fingerprint = static_cast<std::uint32_t>(fields.Unsigned(4));
                fields.Finish();
                insert(result.LooseWaves, id, std::move(value));
            } else throw FormatError("Unsupported nonempty project collection: " + form);
        });
    }
    for (const auto& [id, model] : result.Modulators) {
        const auto* seek = std::get_if<SeekModulation>(&model.Definition.Parameters);
        if (!seek) continue;
        const auto owner = result.Parameters.find(model.Definition.Owner);
        if (owner == result.Parameters.end() || model.Definition.PropertyId != 2) throw FormatError("Seek modulation without its parameter");
        auto& parameter = owner->second;
        parameter.SeekSpeed = seek->AscendingSpeed;
        parameter.DescendingSeekSpeed = seek->DescendingSpeed;
        parameter.Flags = seek->Asymmetric ? parameter.Flags | 4u : parameter.Flags & ~4u;
        for (auto& [number, property] : parameter.Properties) {
            property.Modulators.erase(std::remove(property.Modulators.begin(), property.Modulators.end(), id), property.Modulators.end());
            static_cast<void>(number);
        }
    }
    if (!format.HasEventDistances()) {
        for (auto& [id, model] : result.Events) {
            auto& event = model.Definition;
            const auto master = result.Buses.find(event.MasterBus);
            if (master == result.Buses.end()) continue;
            for (const auto* chain : {&master->second.PreEffects, &master->second.PostEffects}) {
                for (const auto& item : *chain) {
                    const auto effect = result.Effects.find(item.Id);
                    if (effect == result.Effects.end() || effect->second.Type != 27) continue;
                    const auto settings = PannerConfiguration(effect->second.Parameters);
                    if (!std::isfinite(settings.MinimumDistance) || !std::isfinite(settings.MaximumDistance)
                        || settings.MinimumDistance < 0 || settings.MaximumDistance < settings.MinimumDistance) {
                        throw FormatError("Invalid legacy panner attenuation range");
                    }
                    event.MinimumDistance = settings.MinimumDistance;
                    event.MaximumDistance = settings.MaximumDistance;
                }
            }
        }
    }
    return result;
}
}
