#pragma once

// Carried draw state audit (FOREVERVIEWER_STATE_AUDIT).
//
// The renderer's draw state carries over from draw to draw as GL's does:
// a stage of the frame (named by its DrawProfile mark) reads whatever an
// earlier stage left in the fields and constant words it does not set
// itself. The audit finds those reads: each DrawState marks the fields and
// constant words written since the current stage began (writes, snapshots
// and restores carry the marks), and each draw records the fields and
// uniforms it depends on that the stage did not write.
//
// FOREVERVIEWER_STATE_AUDIT=report prints every stage's carried reads at
// exit, as contract lines for state_audit_contracts.inc; =check aborts at
// the end of a stage that read carried state its contract does not declare
// (vkcheck runs it), so that stages scheduled apart stay exact as the code
// changes. =writers reports as =report does, and also prints which stages
// last wrote what each stage reads carried ("W reader | item | writers";
// "prev " marks a write in the previous frame, "initial" none). Draws must go through DrawState: run with FOREVERVIEWER_PACKETS=0
// and the resident path off (packets and resident windows replay recorded
// states; the image checks hold them to this code's results).

#include <cstdint>
#include <string>

namespace foreverviewer::vk {

class Program;

// The carried fields a draw can depend on (one bit each).
enum AuditField : std::uint32_t {
    AuditProgram = 1u << 0,
    AuditTopology = 1u << 1,
    AuditPolygonMode = 1u << 2,
    AuditCull = 1u << 3,            // enable, face, front face
    AuditDepthTest = 1u << 4,
    AuditDepthWrite = 1u << 5,
    AuditDepthCompare = 1u << 6,
    AuditDepthBias = 1u << 7,       // enable
    AuditDepthBiasValues = 1u << 8,
    AuditDepthClamp = 1u << 9,
    AuditStencilTest = 1u << 10,
    AuditStencilState = 1u << 11,   // operations, compare, masks, reference
    AuditBlendEnable = 1u << 12,
    AuditBlendFactors = 1u << 13,   // factors and equations
    AuditColorMask = 1u << 14,
    AuditAlphaToCoverage = 1u << 15,
    AuditZeroToOne = 1u << 16,
    AuditClipPlanes = 1u << 17,
    AuditProvoking = 1u << 18,
    AuditViewport = 1u << 19,
    AuditDepthRange = 1u << 20,
    AuditScissorEnable = 1u << 21,
    AuditScissorBox = 1u << 22,
    AuditBlendConstants = 1u << 23,
    AuditLineWidth = 1u << 24,
    AuditTopOrigin = 1u << 25,
    AuditVertexInput = 1u << 26,
    AuditFieldCount = 27u,
};

class StateAudit {
public:
    enum class Mode { Off, Report, Check, Writers };
    static Mode Get();
    static bool On() {
        static const bool on = Get() != Mode::Off;
        return on;
    }
    // Counts stages: a DrawState's marks are for the stage they were made in.
    static std::uint64_t Generation();
    // The stage that ends here (its DrawProfile mark): its carried reads are
    // checked (Check) or kept for the report, and the next stage begins.
    static void Stage(const char *name);
    // Carried reads in the current stage, with the generations of the
    // stages that last wrote them (per field bit; 0: none).
    static void ReadFields(std::uint32_t fields, const std::uint64_t *writers = nullptr);
    static void ReadConstant(const Program &program, const std::string &uniform, std::uint64_t writer = 0u);
    static const char *FieldName(std::uint32_t bit);
};

}  // namespace foreverviewer::vk
