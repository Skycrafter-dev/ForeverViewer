#include "format/archive/system_archive_nod.h"

#include <algorithm>
#include <unordered_map>
#include <unordered_set>

#include "engine/core/native_crt_sort.h"
#include "engine/resources/system_fid_file.h"
#include "engine/resources/system_fids.h"
#include "engine/resources/system_file_operations.h"
#include "engine/resources/system_manager_file.h"

const std::vector<CSystemArchiveNod::ExternalReference> &
CSystemArchiveNod::ExternalReferences(void) const {
    return externalRefs;
}

u32 CSystemArchiveNod::BodyOffset(void) const { return bodyOffset; }

void CSystemArchiveNod::SetMemoryReferenceContext(const MemoryReferenceContext *context) {
    memoryReferenceContext = context;
}

bool CSystemArchiveNod::WriteMemoryReferences(
        CClassicArchive &archive, const std::vector<ExternalReference> &references,
        MemoryReferenceContext *context) {
    const auto natural = [&](u32 value) {
        const unsigned long wire = value;
        archive.WriteNatural(&wire, 1u, 0);
    };
    const auto string = [&](const CFastStringInt &value) {
        CFastString text;
        value.GetUtf8OrAscii(text);
        archive.DoString(&text, 1u);
    };
    const auto fail = [&]() { archive.Fail(); return false; };
    if (!archive.IsWriting() || !archive.IsMemoryArchive() ||
        archive.IsTextMode() || references.size() > 50000u) return fail();
    if (context != nullptr) context->foreignLocations.clear();
    natural(static_cast<u32>(references.size()));
    if (references.empty()) return archive.Good();
    auto *engine = CSystemEngine::GetCurrent();
    if (engine == nullptr) return fail();
    CSystemFidsDrive temporaryDrive;
    CSystemFids *base = engine->GetLocationData();
    if (base == nullptr) base = &temporaryDrive;
    CSystemFids *root = base->GetRoot();
    CSystemFids *common = base;
    CSystemFids *resourceRoot = engine->drives[0].get();
    for (const auto &reference : references) {
        auto *file = dynamic_cast<CSystemFidFile *>(reference.fid);
        if (file == nullptr || file->Location() == nullptr) return fail();
        auto *fileRoot = file->Location()->GetRoot();
        if ((root == resourceRoot && fileRoot != root) ||
            (root != resourceRoot && fileRoot == resourceRoot && !file->IsResourceFile()) ||
            (file->IsResourceFile() && !file->resourceIndex.has_value())) return fail();
        if (fileRoot == root) {
            while (common != nullptr && !common->IsOneBaseOf(file->Location())) common = common->Parent();
            if (common == nullptr) return fail();
        }
    }
    // ExtractExternalLocations marks the reference paths and the save base,
    // copies just those branches, sorts siblings, then numbers them depth-first.
    std::unordered_set<CSystemFids *> marked;
    const auto mark = [&](CSystemFids *location) {
        for (u32 depth = 0u; location != common; ++depth, location = location->Parent()) {
            if (location == nullptr || depth >= 128u) return false;
            marked.insert(location);
            if (marked.size() > 50000u) return false;
        }
        return true;
    };
    if (!mark(base)) return fail();
    for (const auto &reference : references)
        if (reference.fid->Location()->GetRoot() == root && !mark(reference.fid->Location())) return fail();
    u32 back = 0u;
    for (auto *location = base; location != common; location = location->Parent()) ++back;
    natural(back);
    std::unordered_map<CSystemFids *, u32> indices{{common, 0u}};
    const auto folders = [&](const auto &self, CSystemFids &parent) -> bool {
        std::vector<CSystemFidsFolder *> children;
        for (const auto &child : parent.childTrees) {
            if (marked.find(child.Get()) == marked.end()) continue;
            auto *folder = dynamic_cast<CSystemFidsFolder *>(child.Get());
            if (folder == nullptr) return false;
            children.push_back(folder);
        }
        if (dynamic_cast<CSystemFidsFolder *>(&parent) != nullptr) {
            tmnf::native_crt_sort_detail::Sort(children, 0,
                    static_cast<std::ptrdiff_t>(children.size()) - 1,
                    [](const auto *left, const auto *right) {
                        return left->DirName().CompareNoCase(right->DirName().Param(), 0u);
                    });
        }
        natural(static_cast<u32>(children.size()));
        for (auto *child : children) {
            indices.emplace(child, static_cast<u32>(indices.size()));
            string(child->DirName());
            if (!self(self, *child)) return false;
        }
        return archive.Good();
    };
    if (!folders(folders, *common)) return fail();
    for (const auto &reference : references) {
        auto &file = *static_cast<CSystemFidFile *>(reference.fid);
        natural(file.ArchiveFlags());
        if (file.IsResourceFile()) natural(static_cast<u32>(*file.resourceIndex));
        else string(file.FileName());
        natural(reference.nodeIndex);
        natural(reference.useFile ? 1u : 0u);
        if (file.IsResourceFile()) continue;
        auto *location = file.Location();
        if (location->GetRoot() == root) {
            natural(indices.at(location));
        } else {
            if (context == nullptr) return fail();
            auto &locations = context->foreignLocations;
            const auto found = std::find(locations.begin(), locations.end(), location);
            const auto index = static_cast<u32>(found - locations.begin());
            if (found == locations.end()) locations.push_back(location);
            natural(0x80000000u + index);
        }
    }
    return archive.Good();
}

bool CSystemArchiveNod::ReadExternalFolders(
        std::vector<std::unique_ptr<CSystemFids>> &folders,
        u32 &remaining, u32 depth) {
    unsigned long count = 0u;
    ReadNatural(&count, 1u, 0);
    if (!Good() || count > remaining || depth > 128u) return false;
    remaining -= static_cast<u32>(count);
    for (unsigned long index = 0u; index < count; ++index) {
        std::unique_ptr<CSystemFidsFolder> folder(
                systemEngine->GetManagerFile().CreateFidsFolder());
        if (folder == nullptr) return false;
        CFastString name;
        DoString(&name, 1u);
        if (!Good()) return false;
        // ArchiveFids reads the raw name, unlike SetDirName's slash stripping.
        folder->dirName.SetString(name.Param());
        folder->UpdatedDirName();
        std::vector<std::unique_ptr<CSystemFids>> children;
        if (!ReadExternalFolders(children, remaining, depth + 1u)) return false;
        for (auto &child : children) folder->AdoptTree(std::move(child));
        folders.emplace_back(std::move(folder));
    }
    return true;
}

void CSystemArchiveNod::InsertExternalLocations(
        CSystemFids &base,
        std::vector<std::unique_ptr<CSystemFids>> &folders) {
    externalLocations.assign(1u, &base);
    std::unordered_map<CSystemFids *, std::size_t> indices;
    const auto indexTree = [&](const auto &self, CSystemFids *tree) -> void {
        indices.emplace(tree, externalLocations.size());
        externalLocations.push_back(tree);
        for (const auto &child : tree->childTrees) self(self, child.Get());
    };
    std::vector<CSystemFids *> roots;
    for (const auto &tree : folders) {
        roots.push_back(tree.get());
        indexTree(indexTree, tree.get());
    }
    const auto clearTravel = [&](const auto &self, CSystemFids *tree) -> void {
        CSystemFids::SetTravelInfo(tree, 0u);
        for (const auto &child : tree->childTrees) self(self, child.Get());
    };
    const auto merge = [&](const auto &self, CSystemFids &destination,
                           const std::vector<CSystemFids *> &incoming) -> void {
        // AddCompareTree searches only the children present on entry. Newly
        // inserted, equally named siblings remain distinct reference locations.
        const std::size_t originalCount = destination.childTrees.size();
        for (CSystemFids *tree : incoming) {
            CSystemFids *match = nullptr;
            for (std::size_t index = 0u; index < originalCount; ++index) {
                CSystemFids *existing = destination.childTrees[index].Get();
                if (existing->IsEqualFids(tree)) { match = existing; break; }
            }
            if (match != nullptr) {
                std::vector<CSystemFids *> children;
                for (const auto &child : tree->childTrees) children.push_back(child.Get());
                self(self, *match, children);
                externalLocations[indices.at(tree)] = match;
            } else {
                clearTravel(clearTravel, tree);
                destination.AddTree(tree);
            }
        }
    };
    merge(merge, base, roots);
    // AddTree transfers nested ownership. Imported roots had no owning parent;
    // adopt their already registered entries without notifying or reordering.
    for (auto &tree : folders) {
        if (tree->parent == nullptr) continue;
        for (auto &entry : tree->parent->childTrees) {
            if (entry.Get() == tree.get()) {
                entry = CSystemFids::ChildEntry(std::move(tree));
                break;
            }
        }
    }
}

int CSystemArchiveNod::DoLoadRef(void) {
    const auto fail = [this]() { Fail(); return 0; };
    if (fid == nullptr || ArchiveBuffer() == nullptr) return fail();
    externalRefs.clear();
    unresolvedFids.clear();
    externalLocations.clear();
    CMwNod *owner = fid->GetNod(CSystemFidParameters::GetCurrentParameters());
    unsigned long count = 0u;
    ReadNatural(&count, 1u, 0);
    if (!Good() || count > 50000u) return fail();
    if (count == 0u) {
        bodyOffset = static_cast<u32>(ArchiveBuffer()->GetCurOffset());
        return 1;
    }
    if (systemEngine == nullptr) return fail();
    CSystemFids *data = systemEngine->GetLocationData();
    // The no-data-location host path needs the native temporary-drive contract.
    // Do not reinterpret its references relative to the process directory.
    if (data == nullptr) return fail();
    if (fid->ArchiveFlags() == 8u) fid->location = data;
    unsigned long ancestor = 0u;
    ReadNatural(&ancestor, 1u, 0);
    CSystemFids *base = fid->Location();
    for (unsigned long level = 0u; base != nullptr && level < ancestor; ++level) {
        base = base->Parent();
    }
    if (base == nullptr || ((fid->ArchiveFlags() & 1u) != 0u &&
        (fid->ArchiveFlags() & 4u) == 0u && !data->IsOneBaseOf(base))) base = data;
    std::vector<std::unique_ptr<CSystemFids>> folders;
    u32 remainingFolders = 50000u;
    if (!Good() || !ReadExternalFolders(folders, remainingFolders, 0u)) return fail();
    InsertExternalLocations(*base, folders);
    folders.clear();
    externalRefs.resize(count);
    for (auto &reference : externalRefs) {
        unsigned long flags = 0u;
        ReadNatural(&flags, 1u, 0);
        if (!Good()) return fail();
        std::unique_ptr<CSystemFid> temporary(
                systemEngine->GetManagerFile().CreateFidFromArchiveFlags(static_cast<u32>(flags)));
        if (temporary == nullptr) return fail();
        temporary->archiveFlags = static_cast<u32>(flags);
        auto *file = dynamic_cast<CSystemFidFile *>(temporary.get());
        // A memory FID has no file-name payload; file/resource table resolution
        // cannot treat it as a CSystemFidFile (as a filename-only parser would).
        if (file == nullptr) return fail();
        if (file->IsResourceFile()) {
            unsigned long resource = 0u;
            ReadNatural(&resource, 1u, 0);
            file->resourceIndex = resource;
        } else {
            CFastString name;
            DoString(&name, 1u);
            file->fileName.SetString(name.Param());
        }
        unsigned long nodeIndex = 0u, useFile = 0u;
        ReadNatural(&nodeIndex, 1u, 0);
        if (archiveVersion >= 5u) ReadNatural(&useFile, 1u, 0);
        if (!Good() || nodeIndex >= internalRefs.size()) return fail();
        reference.nodeIndex = static_cast<u32>(nodeIndex);
        reference.useFile = useFile != 0u;
        CSystemFid *selected = nullptr;
        if (file->IsResourceFile()) {
            selected = systemEngine->FindFidResource(file);
        } else {
            unsigned long folderIndex = 0u;
            ReadNatural(&folderIndex, 1u, 0);
            if (!Good()) return fail();
            reference.folderIndex = static_cast<u32>(folderIndex);
            if (folderIndex < externalLocations.size()) {
                file->location = externalLocations[folderIndex];
            } else {
                if (fid->ArchiveFlags() != 8u || memoryReferenceContext == nullptr ||
                    folderIndex < 0x80000000u) return fail();
                const auto index = folderIndex - 0x80000000u;
                if (index >= memoryReferenceContext->foreignLocations.size()) return fail();
                file->location = memoryReferenceContext->foreignLocations[index];
                if (file->location == nullptr) return fail();
            }
            selected = systemEngine->FindFidFile(file);
        }
        if (selected == nullptr) {
            selected = systemEngine->FindOrAddFidAt(file->Location(), file->FileName());
        }
        std::unique_ptr<CSystemFidParameters::Scope> cachedScope;
        if (selected != nullptr) {
            if (auto *cached = selected->ParametrizedGetFid(
                    CSystemFidParameters::GetCurrentParameters())) {
                cachedScope = std::make_unique<CSystemFidParameters::Scope>(cached->Parameters(), 0);
                selected = cached;
            }
        }
        CSystemFid *original = selected;
        if (selected != nullptr && activeCollectedParameters != nullptr) {
            CSystemFidParameters::GetCurrentParameters().Remap(
                    original, selected, *activeCollectedParameters, owner);
        }
        CMwNod *node = nullptr;
        for (;;) {
            const AssetType type = selected != nullptr && activeCollectedParameters != nullptr
                    ? selected->GetAssetType() : AssetType::Unknown;
            if (type != AssetType::Unknown && reference.useFile) {
                auto *loadable = selected->ParametrizedGetLoadableFid();
                if (std::find(deferredFids.begin(), deferredFids.end(), loadable) == deferredFids.end()) {
                    deferredFids.push_back(loadable);
                }
            }
            node = selected != nullptr && !reference.useFile
                    ? selected->GetNod(CSystemFidParameters::GetCurrentParameters()) : nullptr;
            if ((selected != nullptr && (reference.useFile || node != nullptr)) ||
                (static_cast<u32>(archiveMode) & 4u) == 0u) break;
            CSystemFid *target = selected != nullptr ? selected : temporary.get();
            int loaded = 0;
            {
                CSystemFidParameters::Scope targetScope(selected, type == AssetType::Unknown
                        ? AnyAssetAudience() : AssetAudience(type));
                if (!reference.useFile) loaded = LoadFromFid(node, target, Archive_Default);
            }
            if (loaded != 0) break;
            if (node != nullptr) {
                // A failed Text/HLSL import can return an admitted zero-ref
                // node. This consumer abandons it before retrying or failing.
                CMwNodRef<CMwNod> abandoned(node);
                node = nullptr;
            }
            if (original != nullptr && selected != original) {
                cachedScope.reset();
                cachedScope = std::make_unique<CSystemFidParameters::Scope>(original->Parameters(), 0);
                selected = original;
                continue;
            }
            const u32 targetFlags = target->ArchiveFlags();
            auto *targetFile = dynamic_cast<CSystemFidFile *>(target);
            if (reference.useFile && targetFile != nullptr &&
                (targetFlags == 1u || targetFlags == 3u || targetFlags == 5u || targetFlags == 7u)) {
                CFastStringInt fullName;
                targetFile->GetFullName(fullName, 0, 0);
                const auto *operations = tmnf::platform::GetSystemFileOperations();
                if (operations != nullptr && operations->ReadMetadata(fullName).exists) {
                    selected = systemEngine->FindOrAddFidAt(nullptr, fullName);
                    break;
                }
            }
            return fail();
        }
        cachedScope.reset();
        if (selected != nullptr) {
            reference.fid = node != nullptr ? node->fid : selected;
        } else {
            reference.fid = temporary.get();
            unresolvedFids.emplace_back(std::move(temporary));
        }
        if (activeCollectedParameters != nullptr && !reference.useFile && node != nullptr &&
            std::find(childFids.begin(), childFids.end(), reference.fid) == childFids.end()) {
            childFids.push_back(reference.fid);
        }
    }
    bodyOffset = static_cast<u32>(ArchiveBuffer()->GetCurOffset());
    return Good() ? 1 : 0;
}
