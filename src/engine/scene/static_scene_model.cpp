#include "engine/scene/static_scene_model.h"
#include <algorithm>
#include <utility>
#include <new>

StaticSceneModel::StaticSceneModel(StaticSolidPrototype prototype,
                                   const GmIso4 &worldIso,
                                   StaticScenePurpose purpose)
        : prototype_(std::move(prototype)),
          worldIso_(worldIso),
          purpose_(purpose) {}

const StaticSolidPrototype &StaticSceneModel::Prototype() const {
    return prototype_;
}

const GmIso4 &StaticSceneModel::WorldIso() const {
    return worldIso_;
}

StaticScenePurpose StaticSceneModel::Purpose() const {
    return purpose_;
}

void StaticSceneModel::SetProvenance(StaticSceneProvenance provenance) {
    provenance_ = std::move(provenance);
}

const StaticSceneProvenance &StaticSceneModel::Provenance() const {
    return provenance_;
}

void StaticSceneModel::SetLifetime(StaticSceneLifetime lifetime) {
    lifetime_ = lifetime;
}

void StaticSceneModel::SetRenderCorpusesUseChildSolids(bool enabled) {
    renderCorpusesUseChildSolids_ = enabled;
}

bool StaticSceneModel::RenderCorpusesUseChildSolids() const {
    return renderCorpusesUseChildSolids_;
}

const std::optional<StaticSceneLifetime> &StaticSceneModel::Lifetime() const {
    return lifetime_;
}

void StaticSceneModel::SetItemProperties(
        const CHmsItem::Properties &properties) {
    itemProperties_ = properties;
}

const std::optional<CHmsItem::Properties> &
StaticSceneModel::ItemProperties() const {
    return itemProperties_;
}

void StaticSceneModel::SetRenderRepresentation(
        StaticScenePurpose purpose,
        const CHmsItem::Properties &properties) {
    renderPurpose_ = purpose;
    renderItemProperties_ = properties;
}

bool StaticSceneModel::HasRenderRepresentationOverride() const {
    return renderPurpose_.has_value();
}

StaticScenePurpose StaticSceneModel::RenderPurpose() const {
    return renderPurpose_.value_or(purpose_);
}

const std::optional<CHmsItem::Properties> &
StaticSceneModel::RenderItemProperties() const {
    return renderItemProperties_.has_value()
            ? renderItemProperties_
            : itemProperties_;
}

void StaticSceneModel::SetCheckpoint(
        CGameCtnReplayCheckpointTrigger::RaceCheckpointIdentity identity,
        std::optional<GmIso4> spawnIso) {
    checkpointIdentity_ = identity;
    checkpointSpawnIso_ = std::move(spawnIso);
}

const std::optional<
        CGameCtnReplayCheckpointTrigger::RaceCheckpointIdentity> &
StaticSceneModel::CheckpointIdentity() const {
    return checkpointIdentity_;
}

const std::optional<GmIso4> &StaticSceneModel::CheckpointSpawnIso() const {
    return checkpointSpawnIso_;
}

void StaticSceneModelCollection::Clear() {
    models_.clear();
    retiredRenderModels_.clear();
    renderOnlyModels_.clear();
    leafEmitters_.clear();
    fog_.reset();
    ambient_.reset();
    directionalLight_.reset();
    water_.reset();
    complete_ = true;
}

bool StaticSceneModelCollection::Reserve(std::size_t count) {
    try {
        models_.reserve(count);
        return true;
    } catch (const std::bad_alloc &) {
        models_.clear();
        return false;
    }
}

void StaticSceneModelCollection::KeepAuthoredOnly() {
    const auto notAuthored = [](const StaticSceneModel &model) {
        return !model.Provenance().authored;
    };
    // Render-only models follow the kept model before theirs.
    std::vector<std::size_t> keptBefore(models_.size() + 1u, 0u);
    for (std::size_t index = 0u; index < models_.size(); ++index)
        keptBefore[index + 1u] = keptBefore[index] + (notAuthored(models_[index]) ? 0u : 1u);
    std::vector<RenderOnlyModel> renderOnly;
    for (auto &entry : renderOnlyModels_) {
        if (notAuthored(entry.model)) continue;
        entry.afterModel = keptBefore[std::min(entry.afterModel, models_.size())];
        renderOnly.push_back(std::move(entry));
    }
    renderOnlyModels_ = std::move(renderOnly);
    models_.erase(std::remove_if(models_.begin(), models_.end(), notAuthored),
                  models_.end());
    retiredRenderModels_.erase(
            std::remove_if(retiredRenderModels_.begin(),
                           retiredRenderModels_.end(), notAuthored),
            retiredRenderModels_.end());
}

bool StaticSceneModelCollection::Add(StaticSceneModel model) {
    try {
        models_.push_back(std::move(model));
        return true;
    } catch (const std::bad_alloc &) {
        return false;
    }
}

const std::vector<StaticSceneModel> &StaticSceneModelCollection::Models()
        const {
    return models_;
}

bool StaticSceneModelCollection::AddRetiredRenderModel(StaticSceneModel model) {
    try {
        retiredRenderModels_.push_back(std::move(model));
        return true;
    } catch (const std::bad_alloc &) {
        return false;
    }
}

const std::vector<StaticSceneModel> &
StaticSceneModelCollection::RetiredRenderModels() const {
    return retiredRenderModels_;
}

bool StaticSceneModelCollection::AddRenderOnlyModel(StaticSceneModel model) {
    return AddRenderOnlyModel(models_.size(), std::move(model));
}

bool StaticSceneModelCollection::AddRenderOnlyModel(std::size_t afterModel, StaticSceneModel model) {
    try {
        renderOnlyModels_.push_back({afterModel, std::move(model)});
        return true;
    } catch (const std::bad_alloc &) {
        return false;
    }
}

const std::vector<StaticSceneModelCollection::RenderOnlyModel> &
StaticSceneModelCollection::RenderOnlyModels() const {
    return renderOnlyModels_;
}

bool StaticSceneModelCollection::Empty() const {
    return models_.empty();
}

void StaticSceneModelCollection::SetFog(const StaticSceneFog &fog) {
    fog_ = fog;
}

const std::optional<StaticSceneFog> &StaticSceneModelCollection::Fog() const {
    return fog_;
}

void StaticSceneModelCollection::SetAmbient(const StaticSceneAmbient &ambient) {
    ambient_ = ambient;
}

const std::optional<StaticSceneAmbient> &
StaticSceneModelCollection::Ambient() const {
    return ambient_;
}

void StaticSceneModelCollection::SetDirectionalLight(
        const StaticSceneDirectionalLight &light) {
    directionalLight_ = light;
}

const std::optional<StaticSceneDirectionalLight> &
StaticSceneModelCollection::DirectionalLight() const {
    return directionalLight_;
}

void StaticSceneModelCollection::SetWater(const StaticSceneWater &water) {
    water_ = water;
}

const std::optional<StaticSceneWater> &StaticSceneModelCollection::Water() const {
    return water_;
}

void StaticSceneModelCollection::MarkIncomplete() {
    complete_ = false;
}

bool StaticSceneModelCollection::IsComplete() const {
    return complete_;
}

bool StaticSceneModelCollection::AddLeafEmitter(LeafEmitter emitter) {
    try {
        leafEmitters_.push_back(std::move(emitter));
    } catch (const std::bad_alloc &) {
        return false;
    }
    return true;
}

const std::vector<StaticSceneModelCollection::LeafEmitter> &
StaticSceneModelCollection::LeafEmitters() const {
    return leafEmitters_;
}
