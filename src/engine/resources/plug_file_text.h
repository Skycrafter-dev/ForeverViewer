#pragma once

#include "engine/resources/plug_file.h"

struct CClassicBuffer;
struct CSystemFid;
namespace TmnfFormat { struct SystemArchiveNodeCodec; }

struct CPlugFileText : CPlugFile {
    int Import(CSystemFid *source) override;
    int ImportFromBuffer(CClassicBuffer &buffer) override;
    int ImportFromBufferCry(CClassicBuffer &buffer);
    const CFastString &Text() const { return text_; }

protected:
    void SetText(std::string_view text) { text_.Assign(text); }

private:
    friend struct TmnfFormat::SystemArchiveNodeCodec;
    CFastString text_;
    void FilterPrintableChars();
};
