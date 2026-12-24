#include "embeds.h"
#include "note_io.h"
#include "text_buffer.h"
#include "vault_paths.h"
#include <algorithm>

namespace {
using Kind = MarkdownBlock::Kind;
using View = std::wstring_view;

void render(EmbedContent& out, std::shared_ptr<const std::wstring> source, View anchor) {
    MarkdownPreview preview;
    preview.updateSnapshot(source);
    const auto& lines = preview.lines();
    std::size_t begin=0, end=lines.size();
    if (!anchor.empty()) {
        const auto pos=preview.headingPosition(*source,anchor);
        if (!pos) {
            out.error=anchor.starts_with(L"^") ? L"Block not found" : L"Heading not found";
            return;
        }
        begin=std::ranges::lower_bound(lines,*pos,{},&MarkdownPreview::Line::start)-lines.begin();
        if (begin==end) { out.error=L"Reference not found"; return; }
        if (anchor.starts_with(L"^")) {
            end=begin+1;
            const auto* block=preview.blockAt(*pos);
            if (block && block->kind!=Kind::properties &&
                !View(*source).substr(*pos,lines[begin].end-*pos).ends_with(anchor)) {
                while (end<lines.size() && lines[end].start<=block->lastText) ++end;
            } else if (!block) {
                while (begin && lines[begin-1].paragraph && !preview.blockAt(lines[begin-1].start)) --begin;
            }
        } else {
            const int level=MarkdownPreview::headingLevel(lines,begin);
            for (auto i=begin+1;i<lines.size();++i) {
                const int next=MarkdownPreview::headingLevel(lines,i);
                if (next && next<=level) { end=i; break; }
            }
        }
    }
    for (auto i=begin;i<end;++i) {
        const auto& line=lines[i];
        const auto* block=preview.blockAt(line.start);
        if (block && block->kind==Kind::properties) continue;
        if (line.setextUnderline && i && MarkdownPreview::headingLevel(lines,i-1) && !lines[i-1].heading) continue;
        EmbedRow row;
        row.heading=MarkdownPreview::headingLevel(lines,i);
        if (block && block->kind==Kind::code) {
            if (line.fence==MarkdownPreview::Line::Fence::open || line.fence==MarkdownPreview::Line::Fence::close) continue;
            const auto it=std::ranges::lower_bound(block->rows,line.start,{},&BlockRow::start);
            if (it==block->rows.end() || it==block->rows.begin() ||
                (block->closingFence && it+1==block->rows.end())) continue;
            row.text=it->cells.front();
            row.code=true;
        } else if (block && (block->kind==Kind::bullets || block->kind==Kind::callout ||
                             block->kind==Kind::quote || block->kind==Kind::table)) {
            const auto it=std::ranges::lower_bound(block->rows,line.start,{},&BlockRow::start);
            if (it==block->rows.end() || it->start!=line.start) continue;
            if (block->kind==Kind::bullets) {
                if (it->checkbox>=0) row.text.text=(*source)[line.start+it->checkbox]==L' ' ? L"☐  " : L"☑  ";
                else if (!it->numbered) row.text.text=L"•  ";
            }
            if (block->kind==Kind::quote) row.text.text=L"│  ";
            if (it==block->rows.begin() && (block->kind==Kind::table || block->kind==Kind::callout)) row.heading=6;
            for (const auto& cell:it->cells) {
                if (&cell!=&it->cells.front()) row.text.text+=L"   │   ";
                for (auto run:cell.runs) {
                    run.start+=static_cast<std::uint32_t>(row.text.text.size());
                    row.text.runs.push_back(run);
                }
                row.text.text+=cell.text;
            }
        } else {
            // A nested note is a reference, never another file read.
            row.text=preview.formatLine(line);
        }
        auto& text=row.text.text;
        if (anchor.starts_with(L"^") && !row.code) {
            const auto last=text.find_last_not_of(L" \t");
            if (last!=text.npos) text.resize(last+1);
            if (text.ends_with(anchor)) {
                text.resize(text.size()-anchor.size());
                while (!text.empty() && text.back()==L' ') text.pop_back();
            }
        }
        if (text.empty() && out.rows.empty()) continue;
        // Embedded offsets never belong to the host editor.
        std::vector<long>().swap(row.text.sourcePositions);
        out.rows.push_back(std::move(row));
    }
    while (!out.rows.empty() && out.rows.back().text.text.empty()) out.rows.pop_back();
    if (out.rows.empty()) out.error=L"Empty note or section";
}
}

EmbedMap loadEmbeds(const VaultSnapshot& vault,const std::filesystem::path& host,
                    const std::vector<std::wstring>& targets,const EmbedDrafts& drafts,
                    const EmbedMap& previous) {
    EmbedMap result;
    for (const auto& ref:targets) {
        if (result.contains(ref)) continue;
        auto item=std::make_shared<EmbedContent>();
        try {
            const auto split=ref.find(L'#');
            WikiTarget target{ref.substr(0,split),split==ref.npos ? L"" : ref.substr(split+1)};
            const auto resolved=resolveExistingNote(vault,host,target);
            item->path=resolved.file;
            if (resolved.status==LinkStatus::ambiguous) item->error=L"Multiple matches. Include the folder path.";
            else if (resolved.status!=LinkStatus::found) item->error=L"Note not found in this vault";
            else if (samePath(item->path,host) && target.heading.empty()) item->error=L"This note embeds itself";
            else {
                if (const auto it=drafts.find(item->path);it!=drafts.end()) item->draft=it->second;
                else item->stamp=fileStamp(item->path,true);
                const auto old=previous.find(ref);
                if (old!=previous.end() && old->second->path==item->path &&
                    old->second->stamp==item->stamp && old->second->draft==item->draft &&
                    old->second->error.empty()) {
                    result.emplace(ref,old->second);
                    continue;
                }
                if (item->draft) render(*item,item->draft,target.heading);
                else if (item->stamp) {
                    TextBuffer buffer;
                    buffer.load(decode(readBytes(item->path)));
                    if (fileStamp(item->path,true)==item->stamp) render(*item,buffer.snapshot(),target.heading);
                    else item->error=L"Note changed while loading";
                } else item->error=L"Note unavailable";
            }
        } catch (const std::exception&) {
            item->error=L"Cannot read this note";
        }
        if (!item->error.empty()) {
            if (auto old=previous.find(ref);old!=previous.end() && old->second->error==item->error) {
                result.emplace(ref,old->second);
                continue;
            }
            item->rows.clear();
            item->rows.emplace_back().text.text=item->error;
        }
        result.emplace(ref,std::move(item));
    }
    return result;
}
