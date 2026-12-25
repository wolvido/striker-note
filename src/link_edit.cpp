#include "link_edit.h"
#include "note_io.h"
#include "metadata.h"
#include "vault_paths.h"

#include <algorithm>
#include <stdexcept>

namespace fs = std::filesystem;
namespace {
bool pointsTo(const VaultSnapshot& vault, const fs::path& source,
              const std::wstring& name, const fs::path& expected) {
    const auto result = resolveNote(vault, source, {name, {}});
    return result.status == LinkStatus::found && samePath(result.file, expected);
}

std::wstring absoluteLink(const VaultSnapshot& vault, const fs::path& file, bool extension) {
    auto relative = pathInVault(file, vault.root);
    if (!extension) relative.replace_extension();
    return L"/" + relative.generic_wstring();
}

std::wstring escapePath(std::wstring_view path) {
    std::wstring result;
    constexpr auto hex = L"0123456789ABCDEF";
    for (auto c : path) {
        if (std::wstring_view(L" %#()[]?").find(c) != path.npos) {
            result += L'%';
            result += hex[c >> 4];
            result += hex[c & 15];
        } else result += c;
    }
    return result;
}

bool matches(std::wstring_view value, std::wstring_view query, bool prefix) {
    return query.empty() || FindStringOrdinal(prefix ? FIND_STARTSWITH : FIND_FROMSTART,
        value.data(), static_cast<int>(value.size()), query.data(), static_cast<int>(query.size()), TRUE) >= 0;
}
}

std::optional<long> linkStart(std::wstring_view text, long caret, const MarkdownPreview& preview) {
    if (caret < 2 || static_cast<std::size_t>(caret) > text.size()) return {};
    auto i = caret;
    while (i && caret-i <= 260 && std::wstring_view(L"[]|\r\n").find(text[i-1]) == text.npos) --i;
    if (i < 2 || text.substr(i-2,2) != L"[[") return {};
    auto slash = i-2;
    while (slash && text[slash-1] == L'\\') --slash;
    if ((i-slash)%2) return {};
    if (const auto* block = preview.blockAt(i-2); block && block->kind == MarkdownBlock::Kind::code) return {};
    const auto& rows = preview.lines();
    const auto next = std::ranges::upper_bound(rows,i-2,{},&MarkdownPreview::Line::start);
    if (next == rows.begin()) return {};
    const auto& line = *std::prev(next);
    if (!line.blockAvailable) return {};
    for (const auto& span : line.spans) {
        if (line.start+span.start <= i-2 && line.start+span.end > i-2 &&
            (span.style == MarkdownPreview::Style::code || span.style == MarkdownPreview::Style::math ||
             (span.style == MarkdownPreview::Style::marker && line.start+span.start < i-2))) return {};
    }
    return i-2;
}

std::vector<LinkSuggestion> suggestAnchors(const MarkdownPreview& preview,std::wstring_view text,
                                                std::wstring_view query) {
    std::vector<LinkSuggestion> result;
    auto split=query.find(L'#');
    if (split==query.npos) return result;
    std::wstring prefix(query.substr(0,split+1));
    auto filter=query.substr(split+1);
    bool blocks=filter.starts_with(L"^");
    if (blocks) filter.remove_prefix(1);
    const auto& lines=preview.lines();
    for (size_t i=0;i<lines.size() && result.size()<7;++i) {
        const auto& line=lines[i];
        auto raw=text.substr(line.start,line.end-line.start);
        if (line.fence!=MarkdownPreview::Line::Fence::none) continue;
        std::wstring_view anchor;
        if (blocks) {
            if (!line.blockAvailable) continue;
            auto last=raw.find_last_not_of(L" \t");
            if (last==raw.npos) continue;
            raw=raw.substr(0,last+1);
            auto pos=raw.rfind(L'^');
            if (pos==raw.npos || pos==last || (pos && !iswspace(raw[pos-1]))) continue;
            anchor=raw.substr(pos);
            if (!std::ranges::all_of(anchor.substr(1),[](auto c){return iswalnum(c)||c==L'-';})) continue;
        } else {
            if (!MarkdownPreview::headingLevel(lines,i)) continue;
            anchor=raw.substr(line.headingStart,line.headingEnd-line.headingStart);
            if (anchor.empty() || anchor.find_first_of(L"[]|")!=anchor.npos) continue;
        }
        auto label=blocks?raw:anchor;
        if (matches(label,filter,false)) result.push_back({std::wstring(label),prefix+std::wstring(anchor)});
    }
    return result;
}

std::vector<LinkSuggestion> suggestLinks(const VaultSnapshot& vault, const fs::path& source,
                                         std::wstring_view query) {
    struct Match { int rank; const fs::path* file; };
    std::vector<Match> best;
    std::wstring pathQuery(query);
    std::ranges::replace(pathQuery,L'/',L'\\');
    for (const auto& [file,stamp] : vault.notes) {
        // The catalog holds absolute .md paths. Search views into them so a
        // keystroke doesn't allocate a path and title for every vault entry.
        const auto path = std::wstring_view(file.native()).substr(vault.root.native().size());
        const auto relative = path.substr(0,path.size()-3);
        const auto title = relative.substr(relative.rfind(L'\\')+1);
        const int rank = matches(title,query,true) ? 0 : matches(title,query,false) ? 1 :
            matches(relative,pathQuery,false) ? 2 : 3;
        if (rank == 3 || relative.find_first_of(L"[]#|") != relative.npos) continue;
        const auto pos = std::ranges::upper_bound(best, rank, {}, &Match::rank);
        if (best.size() < 7 || pos != best.end()) best.insert(pos, {rank, &file});
        if (best.size() > 7) best.pop_back();
        if (best.size() == 7 && best.back().rank == 0) break;
    }
    std::vector<LinkSuggestion> results;
    for (auto [rank, file] : best) {
        auto target = file->stem().wstring();
        if (vault.partial || isMarkdown(target) || !pointsTo(vault,source,target,*file))
            target = absoluteLink(vault,*file,true);
        if (target.find_first_of(L"[]#|") != target.npos) continue;
        results.push_back({pathInVault(*file,vault.root).replace_extension().generic_wstring(), std::move(target)});
    }
    return results;
}

std::vector<LinkChange> RenameLinks::edits(const fs::path& source, std::wstring_view text) const {
    std::vector<LinkChange> changes;
    if (!tags && text.find(L'[') == text.npos) return changes;
    // Map normalized preview rows back to original offsets, including mixed CRLF/LF.
    std::wstring normalized;
    normalized.reserve(text.size());
    std::vector<long> starts{0};
    for (std::size_t i=0; i<text.size(); ++i) {
        if (text[i] != L'\r' && text[i] != L'\n') { normalized += text[i]; continue; }
        if (text.substr(i,2) == L"\r\n") ++i;
        normalized += L'\r';
        starts.push_back(static_cast<long>(i+1));
    }
    MarkdownPreview preview(false);
    const auto raw=std::make_shared<const std::wstring>(std::move(normalized));
    preview.updateSnapshot(raw);
    if (tags) {
        const auto& old = from.native();
        for (const auto& field : metadata(*raw,preview)) {
            if (!field.tag || field.value.size()<old.size() ||
                (field.value.size()>old.size() && field.value[old.size()]!=L'/') ||
                CompareStringOrdinal(field.value.c_str(),static_cast<int>(old.size()),old.c_str(),
                                     static_cast<int>(old.size()),TRUE)!=CSTR_EQUAL) continue;
            const auto& lines = preview.lines();
            const auto row = std::prev(std::ranges::upper_bound(lines,field.start,{},&MarkdownPreview::Line::start));
            const auto offset = starts[row-lines.begin()] + field.start-row->start;
            changes.push_back({offset,offset+static_cast<long>(old.size()),to.native()});
        }
        return changes;
    }
    const auto original=relocated(source,to,from);
    std::size_t row = 0;
    for (const auto& line : preview.lines()) {
        const auto start = starts[row++];
        if (line.links.empty()) continue;
        if (const auto* block = preview.blockAt(line.start); block && block->kind == MarkdownBlock::Kind::code) continue;
        for (auto [left,right] : line.links) {
            const auto raw = text.substr(start+left,right-left);
            const bool wiki = raw.starts_with(L"[[");
            auto path = MarkdownPreview::destination(raw);
            path = path.substr(0,path.find(L'#'));
            while (!path.empty() && iswspace(path.back())) path.remove_suffix(1);
            if (path.empty()) continue;
            auto name = wiki ? std::wstring(path) : decodeMarkdownPath(path);
            if (name.find(L'\0') != name.npos) continue;
            const auto leaf = name.find_last_of(L"/\\")+1;
            const bool extension = isMarkdown(name);
            if (left && text[start+left-1] == L'!' && !extension && fs::path(name).has_extension()) {
                if (fs::path(name).has_root_path() || name.find(L':')!=name.npos) continue;
                // Attachments resolve folder-first, then from the vault root.
                fs::path target;
                for (auto base:{original.parent_path(),before.root}) {
                    auto candidate=(base/name).lexically_normal();
                    if (pathInVault(candidate,before.root).empty()) continue;
                    auto moved=relocated(candidate,from,to);
                    std::error_code ec;
                    if (fs::is_regular_file(moved,ec)) { target=moved; break; }
                }
                if (target.empty() || (source.parent_path()/name).lexically_normal()==target) continue;
                if (original==source && !withinPath(target,to)) continue;
                name=target.lexically_relative(source.parent_path()).generic_wstring();
            } else {
                // For a single renamed file, unrelated sources can skip all other basenames.
                if (original==source && before.notes.contains(from) &&
                    !samePath(name.substr(leaf),extension?from.filename():from.stem())) continue;
                auto resolved=resolveNote(before,original,{name,{}});
                if (resolved.status!=LinkStatus::found) continue;
                auto target=relocated(resolved.file,from,to);
                if (original==source && target==resolved.file) continue;
                if (target.filename()!=resolved.file.filename())
                    name.replace(leaf,name.npos,extension ? target.filename().wstring() : target.stem().wstring());
                if (leaf && target.parent_path()!=resolved.file.parent_path()) {
                    auto file=pathInVault(target,after.root);
                    if (!extension) file.replace_extension();
                    name=file.generic_wstring();
                    if (path.starts_with(L"/")) name.insert(0,1,L'/');
                }
                if (!pointsTo(after,source,name,target) || (!extension && isMarkdown(name)))
                    name=absoluteLink(after,target,true);
            }
            if (wiki && name.find_first_of(L"#[]|") != name.npos)
                throw std::runtime_error("Unrepresentable wiki target");
            const auto offset = static_cast<long>(path.data()-text.data());
            auto replacement = wiki ? name : escapePath(name);
            if (path != replacement)
                changes.push_back({offset,offset+static_cast<long>(path.size()),std::move(replacement)});
        }
    }
    return changes;
}

RenameLinks RenameLinks::run(const fs::path& root, const fs::path& from, const fs::path& to,
                             RenameAccess& access, bool tags) {
    RenameLinks plan;
    plan.tags=tags;
    plan.from = from;
    plan.to = to;
    const auto vault = VaultCatalog::scan(root,{},[]{ return false; });
    if (vault->partial || (!tags && ((!vault->notes.contains(to) && !vault->folders.contains(to)) || (!samePath(from,to) && vault->notes.contains(from)))))
        throw std::runtime_error("Cannot reconstruct previous names");
    plan.after.root = plan.before.root = root;
    plan.after.notes = plan.before.notes = vault->notes;
    if (!tags) {
        plan.before.notes.clear();
        for (const auto& [file,stamp]:plan.after.notes)
            plan.before.notes.emplace(relocated(file,to,from),stamp);
    }
    const auto canonicalRoot = fs::canonical(root);
    for (const auto& [file,stamp] : vault->notes) {
        try {
            {
                std::lock_guard lock(access.mutex_);
                if (access.claimed_.contains(file)) continue;
            }
            const auto bytes = readBytes(file);
            if (tags ? bytes.find('#')==bytes.npos && bytes.find("---")==bytes.npos :
                       bytes.find('[')==bytes.npos) continue;
            auto text = decode(bytes);
            const auto changes = plan.edits(file,text);
            if (changes.empty()) continue;
            for (auto it=changes.rbegin(); it!=changes.rend(); ++it)
                text.replace(it->start,it->end-it->start,it->replacement);
            const auto updated = encode(text,bytes.starts_with(utf8Bom));
            std::lock_guard lock(access.mutex_);
            if (access.claimed_.contains(file)) continue;
            if (pathInVault(fs::canonical(file),canonicalRoot).empty() || fileStamp(file,true) != stamp ||
                writeNote(file,updated,bytes).status != SaveStatus::saved) {
                ++plan.skipped;
                continue;
            }
            plan.written.push_back(file);
        } catch (const std::exception&) { ++plan.skipped; }
    }
    return plan;
}
