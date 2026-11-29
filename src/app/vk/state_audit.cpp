#include "app/vk/state_audit.h"

#include "app/vk/program.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <vector>

namespace foreverviewer::vk {

namespace {

// A stage's declared carried reads: field names and "program/uniform"
// entries ("program/*" for all of a program's), ';'-separated.
struct Contract {
    const char *stage;
    const char *fields;
    const char *constants;
};

const Contract Contracts[] = {
#include "app/vk/state_audit_contracts.inc"
};

constexpr const char *FieldNames[AuditFieldCount] = {
        "program", "topology", "polygon-mode", "cull", "depth-test", "depth-write", "depth-compare",
        "depth-bias", "depth-bias-values", "depth-clamp", "stencil-test", "stencil-state", "blend-enable",
        "blend-factors", "color-mask", "alpha-to-coverage", "zero-to-one", "clip-planes", "provoking",
        "viewport", "depth-range", "scissor-enable", "scissor-box", "blend-constants", "line-width",
        "top-origin", "vertex-input"};

struct Reads {
    std::uint32_t fields = 0u;
    std::set<std::string> constants;
};

std::atomic<std::uint64_t> generation{1u};
std::mutex mutex;
Reads current;
std::map<std::string, Reads> observed;
// Writers mode: the stage name of each ended generation, the generation
// the current frame's "frame-start" ended, and per item read in the
// current stage the generations that wrote it; then per reader stage and
// item the writers' names.
std::map<std::uint64_t, const char *> stageNames;
std::uint64_t frameStart = 0u;
std::map<std::string, std::set<std::uint64_t>> currentWriters;
std::map<std::string, std::map<std::string, std::set<std::string>>> observedWriters;

std::vector<std::string> Split(const char *list) {
    std::vector<std::string> parts;
    std::string part;
    for (const char *at = list; ; ++at) {
        if (*at == ';' || *at == '\0') {
            if (!part.empty()) parts.push_back(part);
            part.clear();
            if (*at == '\0') break;
        } else {
            part.push_back(*at);
        }
    }
    return parts;
}

const Contract *ContractOf(const std::string &stage) {
    for (const Contract &contract : Contracts) {
        if (stage == contract.stage) return &contract;
    }
    return nullptr;
}

std::uint32_t FieldsOf(const Contract &contract) {
    std::uint32_t fields = 0u;
    for (const std::string &name : Split(contract.fields)) {
        for (std::uint32_t bit = 0u; bit < AuditFieldCount; ++bit) {
            if (name == FieldNames[bit]) fields |= 1u << bit;
        }
    }
    return fields;
}

bool Declares(const Contract &contract, const std::string &constant) {
    const std::string program = constant.substr(0u, constant.find('/'));
    for (const std::string &entry : Split(contract.constants)) {
        if (entry == constant || entry == program + "/*") return true;
    }
    return false;
}

std::string FieldList(std::uint32_t fields) {
    std::string list;
    for (std::uint32_t bit = 0u; bit < AuditFieldCount; ++bit) {
        if ((fields >> bit & 1u) == 0u) continue;
        if (!list.empty()) list += ';';
        list += FieldNames[bit];
    }
    return list;
}

void PrintWriters() {
    std::lock_guard<std::mutex> lock(mutex);
    for (const auto &[reader, items] : observedWriters) {
        for (const auto &[item, writers] : items) {
            std::string list;
            for (const std::string &writer : writers) list += (list.empty() ? "" : ",") + writer;
            std::fprintf(stderr, "W %s | %s | %s\n", reader.c_str(), item.c_str(), list.c_str());
        }
    }
}

void PrintReport() {
    std::lock_guard<std::mutex> lock(mutex);
    std::fprintf(stderr, "state audit: carried reads by stage (state_audit_contracts.inc lines)\n");
    for (const auto &[stage, reads] : observed) {
        std::string constants;
        for (const std::string &constant : reads.constants) {
            if (!constants.empty()) constants += ';';
            constants += constant;
        }
        std::fprintf(stderr, "{\"%s\", \"%s\",\n \"%s\"},\n", stage.c_str(), FieldList(reads.fields).c_str(),
                     constants.c_str());
    }
}

}  // namespace

StateAudit::Mode StateAudit::Get() {
    static const Mode mode = [] {
        const char *value = std::getenv("FOREVERVIEWER_STATE_AUDIT");
        if (value == nullptr || *value == '\0' || std::strcmp(value, "0") == 0) return Mode::Off;
        if (std::strcmp(value, "report") == 0) {
            std::atexit(PrintReport);
            return Mode::Report;
        }
        if (std::strcmp(value, "writers") == 0) {
            // (atexit runs the last registered first.)
            std::atexit(PrintReport);
            std::atexit(PrintWriters);
            return Mode::Writers;
        }
        return Mode::Check;
    }();
    return mode;
}

std::uint64_t StateAudit::Generation() { return generation.load(std::memory_order_acquire); }

void StateAudit::Stage(const char *name) {
    if (!On()) return;
    std::lock_guard<std::mutex> lock(mutex);
    Reads &stage = observed[name];
    stage.fields |= current.fields;
    stage.constants.insert(current.constants.begin(), current.constants.end());
    if (Get() == Mode::Check && (current.fields != 0u || !current.constants.empty())) {
        const Contract *contract = ContractOf(name);
        const std::uint32_t undeclaredFields = current.fields & ~(contract != nullptr ? FieldsOf(*contract) : 0u);
        std::vector<std::string> undeclared;
        for (const std::string &constant : current.constants) {
            if (contract == nullptr || !Declares(*contract, constant)) undeclared.push_back(constant);
        }
        if (undeclaredFields != 0u || !undeclared.empty()) {
            std::fprintf(stderr, "state audit: stage \"%s\" reads carried state its contract does not declare "
                                 "(state_audit_contracts.inc)\n", name);
            if (undeclaredFields != 0u) std::fprintf(stderr, "  fields: %s\n", FieldList(undeclaredFields).c_str());
            for (const std::string &constant : undeclared) std::fprintf(stderr, "  constant: %s\n", constant.c_str());
            std::fflush(stderr);
            std::abort();
        }
    }
    if (Get() == Mode::Writers) {
        const std::uint64_t ended = generation.load(std::memory_order_acquire);
        stageNames[ended] = name;
        auto &items = observedWriters[name];
        for (const auto &[item, writers] : currentWriters) {
            for (const std::uint64_t writer : writers) {
                const auto named = stageNames.find(writer);
                std::string label = writer == 0u ? "initial" : named != stageNames.end() ? named->second : "?";
                if (writer != 0u && writer <= frameStart) label = "prev " + label;
                if (writer == ended) label = "self";
                items[item].insert(label);
            }
        }
        currentWriters.clear();
        if (std::strcmp(name, "frame-start") == 0) frameStart = ended;
    }
    current = {};
    generation.fetch_add(1u, std::memory_order_acq_rel);
}

void StateAudit::ReadFields(std::uint32_t fields, const std::uint64_t *writers) {
    std::lock_guard<std::mutex> lock(mutex);
    current.fields |= fields;
    if (Get() != Mode::Writers || writers == nullptr) return;
    for (std::uint32_t bit = 0u; bit < AuditFieldCount; ++bit) {
        if ((fields >> bit & 1u) != 0u) currentWriters[std::string("field ") + FieldNames[bit]].insert(writers[bit]);
    }
}

void StateAudit::ReadConstant(const Program &program, const std::string &uniform, std::uint64_t writer) {
    std::lock_guard<std::mutex> lock(mutex);
    current.constants.insert(program.Name() + "/" + uniform);
    if (Get() == Mode::Writers) currentWriters[program.Name() + "/" + uniform].insert(writer);
}

const char *StateAudit::FieldName(std::uint32_t bit) { return bit < AuditFieldCount ? FieldNames[bit] : "?"; }

}  // namespace foreverviewer::vk
