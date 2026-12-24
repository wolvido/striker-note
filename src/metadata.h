#pragma once
#include "preview.h"

struct MetadataField {
    std::wstring key, value;
    long start;
    bool tag;
};

bool tagChar(wchar_t c);
bool validTag(std::wstring_view name);
std::size_t frontmatterEnd(std::wstring_view source);
std::vector<MetadataField> metadata(std::wstring_view source, const MarkdownPreview& preview);
std::optional<long> tagPrefix(std::wstring_view source, long caret, const MarkdownPreview& preview);
MarkdownBlock propertiesBlock(std::wstring_view source, std::size_t end);
