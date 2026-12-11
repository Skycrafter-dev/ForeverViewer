#pragma once

#include <memory>
#include <string>

#include "engine/scene/scene_leaves.h"

struct CPlugFilePack;

using BlockInfoLeavesModel = SceneLeavesModel;
using BlockInfoLeafEmitter = SceneLeafEmitter;

// The leaves model of a CMotionManagerLeaves archive (its inline
// CSceneMobilLeaves and that one's shader), decoded once per pack and path.
std::shared_ptr<const BlockInfoLeavesModel> DecodeBlockInfoLeavesManager(
        const CPlugFilePack &pack, const std::string &managerPlainPath);
