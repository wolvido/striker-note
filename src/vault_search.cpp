#include "vault_search.h"
#include "note_io.h"
#include "preview.h"
#include "metadata.h"
#include <set>
#include "search_store.h"

#include <algorithm>
#include <map>
#include <stdexcept>
#include <utility>

namespace fs = std::filesystem;

namespace {
std::wstring fold(std::wstring_view value) {
    std::wstring out(value);
    if (!out.empty()) CharLowerBuffW(out.data(), static_cast<DWORD>(out.size()));
    return out;
}

bool wordChar(wchar_t ch) {
    WORD flags{};
    return ch == L'_' || (GetStringTypeW(CT_CTYPE1, &ch, 1, &flags) &&
                          (flags & (C1_ALPHA | C1_DIGIT)));
}

std::vector<std::wstring> terms(std::wstring_view input) {
    const auto lower = fold(input);
    std::vector<std::wstring> out;
    for (std::size_t at = 0; at < lower.size() && out.size() < 12;) {
        const auto start = at;
        while (at < lower.size() && wordChar(lower[at])) ++at;
        if (at > start) {
            auto word = lower.substr(start, at - start);
            if (std::ranges::find(out, word) == out.end()) out.push_back(std::move(word));
        } else {
            ++at;
        }
    }
    return out;
}

std::wstring editorLines(std::wstring_view text) {
    std::wstring result;
    result.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'\r' && i + 1 < text.size() && text[i + 1] == L'\n') ++i;
        result += text[i] == L'\n' ? L'\r' : text[i];
    }
    return result;
}

std::wstring compact(std::wstring_view text) {
    std::wstring result;
    bool space = false;
    for (wchar_t ch : text) {
        if (ch == L'\r' || ch == L'\n' || ch == L'\t' || ch == L' ') {
            space = !result.empty();
        } else {
            if (space) result += L' ';
            result += ch;
            space = false;
        }
    }
    return result;
}

std::wstring summaryText(std::wstring_view text) {
    // Keep raw Markdown for matching and the preview. Clean only the list label.
    std::wstring result;
    while(!text.empty()) {
        const auto end=text.find_first_of(L"\r\n");
        auto line=text.substr(0,end);
        auto hashes=line.find_first_not_of(L'#');
        if(hashes>0 && hashes<=6 && hashes<line.size() && line[hashes]==L' ') line.remove_prefix(hashes+1);
        if(line.starts_with(L"- ") || line.starts_with(L"* ")) line.remove_prefix(2);
        if(!line.empty()) {
            if(!result.empty()) result+=L"  ·  ";
            result+=compact(line);
        }
        if(end==text.npos) break;
        text.remove_prefix(end+1);
    }
    for(std::wstring_view marker:{L"**",L"~~",L"=="}) {
        size_t pos=0;
        while((pos=result.find(marker,pos))!=result.npos) {
            auto end=result.find(marker,pos+marker.size());
            if(end==result.npos) break;
            result.erase(end,marker.size());
            result.erase(pos,marker.size());
            pos=end-marker.size();
        }
    }
    return result;
}

SearchStore::Headings headingsFor(std::wstring_view text) {
    SearchStore::Headings headings;
    MarkdownPreview markdown(false);
    markdown.update(text);
    const auto& lines = markdown.lines();
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const auto& line = lines[i];
        if (!MarkdownPreview::headingLevel(lines, i)) continue;
        auto label = markdown.formatLine(line).text;
        if (label.empty()) continue;
        headings.emplace_back(line.start, std::move(label));
    }
    return headings;
}

int titleRank(const std::wstring& lowerTitle, std::wstring_view query, const std::vector<std::wstring>& words) {
    if (lowerTitle == query) return 0;
    if (lowerTitle.starts_with(query)) return 10;
    if (lowerTitle.find(query) != query.npos) return 18;
    if (!words.empty() && std::ranges::all_of(words, [&](const auto& word) {
            return lowerTitle.find(word) != query.npos;
        })) return 25;
    if (query.size() < 2 || query.size() > 100 || lowerTitle.size() > 260) return 1000;
    std::size_t at = 0;
    int skipped = 0;
    for (const auto ch : query) {
        if (ch == L' ') continue;
        const auto next = lowerTitle.find(ch, at);
        if (next == query.npos) { at = query.npos; break; }
        skipped += static_cast<int>(next - at);
        at = next + 1;
    }
    if (at != query.npos && skipped <= 8) return 31 + skipped;
    // A single missing, inserted, substituted, or swapped letter is common
    // when recalling a filename. Limit this to reasonably similar lengths.
    const auto& name = lowerTitle;
    if (query.size() < 3 || name.size() + 1 < query.size() || query.size() + 1 < name.size()) return 1000;
    std::size_t first = 0;
    while (first < std::min(name.size(),query.size()) && name[first] == query[first]) ++first;
    if (name.size() == query.size()) {
        if (first+1 < query.size() && name[first] == query[first+1] && name[first+1] == query[first] &&
            std::wstring_view(name).substr(first+2) == query.substr(first+2)) return 40;
        if (first < query.size() && std::wstring_view(name).substr(first+1) == query.substr(first+1)) return 42;
    } else if (name.size() > query.size()) {
        if (std::wstring_view(name).substr(first+1) == query.substr(first)) return 42;
    } else if (std::wstring_view(name).substr(first) == query.substr(first+1)) {
        return 42;
    }
    return 1000;
}

SearchHit passage(const fs::path& path, const fs::path& root, std::wstring_view text,
                  std::wstring_view query, const std::vector<std::wstring>& words) {
    const auto folder = path.parent_path().lexically_relative(root);
    SearchHit hit{path, path.stem().wstring(), folder == L"." ? std::wstring{} : folder.wstring(),
                  {}, {}, {}, {}, -1};
    const auto lowerText = fold(text);
    std::size_t best = lowerText.find(query);
    std::size_t length = best == text.npos ? 0 : query.size();
    int bestScore = 0;
    if (!length) {
        for (const auto& word : words) {
            std::size_t at = 0;
            for (int attempt = 0; attempt < 30; ++attempt) {
                at = lowerText.find(word, at);
                if (at == text.npos) break;
                const auto nearby = std::wstring_view(lowerText).substr(at > 52 ? at-52 : 0, 155);
                const int score = static_cast<int>(std::ranges::count_if(words, [&](const auto& term) {
                    return nearby.find(term) != nearby.npos;
                }));
                if (score > bestScore) {
                    bestScore = score;
                    best = at;
                    length = word.size();
                }
                ++at;
            }
        }
    }
    const auto center = best == text.npos ? std::size_t{0} : best;
    const auto from = center > 68 ? center - 68 : 0;
    hit.snippet = summaryText(std::wstring_view(text).substr(from, 150));
    if (from) hit.snippet.insert(0, L"…");
    const auto boundary = center ? text.rfind(L'\r', from) : text.npos;
    const auto excerptStart = boundary != text.npos && center-boundary < 420 ? boundary+1 : from;
    hit.excerpt = text.substr(excerptStart, 1100);
    hit.excerptStart = static_cast<long>(excerptStart);
    if (best != text.npos) {
        hit.position = static_cast<long>(best);
        hit.matched = text.substr(best, length);
    }
    return hit;
}

// The catalog owns live membership. The persistent cache is only a projection
// of that catalog, never an authority for which files can be opened.
class Index {
    std::map<fs::path,std::vector<MetadataField>> fields;
    SearchStore store;
    SearchStore::Files files;
    VaultRevision catalog;

    void erase(SearchStore::Files::iterator it) {
        fields.erase(it->first);
        store.remove(it->second);
        files.erase(it);
    }

    void update(const fs::path& path, const FileStamp* observed) {
        auto old = files.find(path);
        if (observed && old != files.end() && *observed == old->second.stamp) return;

        // A save notification may overtake a directory scan. Only stamp a
        // stable read, and retry unavailable notes on the next reconciliation.
        const auto stamp = fileStamp(path, true);
        if (old != files.end()) erase(old);
        if (!stamp) return;
        std::wstring text;
        try {
            text = editorLines(decode(readBytes(path)));
        } catch (const std::runtime_error&) {
            return;
        }
        if (fileStamp(path, true) != stamp) return;
        files.emplace(path, store.insert(path, *stamp, text, headingsFor(text)));
    }

    std::wstring body(const fs::path& path) {
        if (store) return store.body(files.at(path));
        if (!fileStamp(path, true)) throw std::runtime_error("File unavailable");
        return editorLines(decode(readBytes(path)));
    }

    void discard() {
        fields.clear();
        store.close();
        files.clear();
    }

public:
    bool ready() const { return catalog != nullptr; }

    void reset() {
        discard();
        catalog.reset();
    }

    void reconcile(VaultRevision revision, const std::vector<fs::path>& changes,
                   const auto& cancelled) {
        const bool first = !catalog;
        if (revision) catalog = revision;
        if (!catalog) return;
        if (first) files = store.open(catalog->root);
        if (!store) return;
        try {
            store.begin();
            if (revision) {
                for (auto it = files.begin(); it != files.end();) {
                    if (cancelled()) break;
                    const auto member = catalog->notes.find(it->first);
                    if (member == catalog->notes.end() || member->first != it->first) erase(it++);
                    else ++it;
                }
                for (const auto& [path, stamp] : catalog->notes) {
                    if (cancelled()) break;
                    update(path, &stamp);
                }
            }
            for (const auto& path : changes) {
                if (cancelled()) break;
                const auto member = catalog->notes.find(path);
                if (member != catalog->notes.end()) update(member->first, nullptr);
            }
            // A vault switch can interrupt a first build. Each completed file
            // is consistent on its own and can be reused next time.
            store.commit();
        } catch (SearchStore::Error) {
            discard();
        }
    }

    std::vector<SearchHit> search(const std::wstring& input, const std::vector<SearchDraft>& drafts,
                                  const auto& cancelled) {
        if (!catalog || input.empty()) return {};
        try {
            return rank(input, drafts, cancelled);
        } catch (SearchStore::Error) {
            discard();
            return rank(input, drafts, cancelled);
        }
    }

private:
    std::vector<SearchHit> filter(const std::wstring& query, const std::vector<SearchDraft>& drafts,
                                  const auto& cancelled) {
        const bool tags = query.starts_with(L"#");
        const bool list = query==L"#" || query.starts_with(L"##");
        const auto spec = query.substr(list && query.size()>1 ? 2 : 1);
        const auto colon = spec.find(L':');
        const auto key = tags ? spec : compact(spec.substr(0,std::min(colon,spec.size()-1)));
        const auto expected = !tags && colon!=spec.npos ? compact(spec.substr(colon+1,spec.size()-colon-2)) : L"";
        std::map<std::wstring,unsigned> counts;
        std::vector<SearchHit> hits;
        for (const auto& [path,stamp] : catalog->notes) {
            if (cancelled()) return {};
            const auto draft = std::ranges::find(drafts,path,&SearchDraft::path);
            std::vector<MetadataField> temporary;
            auto cached = fields.find(path);
            if (draft!=drafts.end() || cached==fields.end()) {
                try {
                    auto raw = draft!=drafts.end() ? draft->text : std::make_shared<const std::wstring>(body(path));
                    if (raw->starts_with(L"---") || raw->find(L'#')!=raw->npos) {
                        MarkdownPreview preview(false);
                        preview.updateSnapshot(raw);
                        temporary = metadata(*raw,preview);
                    }
                    if (draft==drafts.end() && store)
                        cached = fields.emplace(path,std::move(temporary)).first;
                } catch (const std::runtime_error&) { continue; }
            }
            const auto& data = draft!=drafts.end() || cached==fields.end() ? temporary : cached->second;
            std::set<std::wstring> seen;
            for (const auto& field : data) {
                if (tags && !field.tag) continue;
                const auto value = fold(field.value);
                if (list) {
                    // Opening a parent includes its descendants. Count each
                    // note once even if it declares several sibling tags.
                    for (auto slash=query==L"#" ? value.find(L'/') : value.npos;;slash=value.find(L'/',slash+1)) {
                        const auto name=value.substr(0,slash);
                        if (name!=key && name.find(key)!=name.npos && seen.insert(name).second) ++counts[name];
                        if (slash==value.npos) break;
                    }
                    continue;
                }
                if (tags ? (value!=key && !value.starts_with(key+L"/")) :
                    (fold(field.key)!=key || (!expected.empty() && value!=expected))) continue;
                SearchHit hit;
                hit.path=path;
                hit.title=path.stem().wstring();
                hit.folder=path.parent_path().lexically_relative(catalog->root).wstring();
                hit.snippet=field.key+L" = "+field.value;
                hit.excerpt=hit.snippet;
                hit.matched=field.value;
                hit.position=field.start;
                hit.excerptStart=field.start-static_cast<long>(field.key.size()+3);
                hits.push_back(std::move(hit));
                break;
            }
        }
        for (const auto& [name,count] : counts) {
            SearchHit hit;
            hit.title=L"#"+name;
            hit.folder=std::to_wstring(count)+(count==1 ? L" note" : L" notes");
            hit.snippet=L"Enter to explore   ·   F2 to rename";
            hit.excerpt=hit.folder+L"\r\r"+hit.snippet;
            hits.push_back(std::move(hit));
        }
        return hits;
    }

    std::vector<SearchHit> rank(std::wstring input, const std::vector<SearchDraft>& drafts,
                               const auto& cancelled) {
        if (input.starts_with(L"#") || (input.starts_with(L"[") && input.ends_with(L"]") && input.size()>2))
            return filter(input,drafts,cancelled);
        std::wstring scope;
        if (input.starts_with(L"path:\"")) {
            auto end=input.find(L'"',6);
            if (end!=input.npos) {
                scope=fold(input.substr(6,end-6))+L"/";
                input.erase(0,end+1);
                input.erase(0,input.find_first_not_of(L" "));
            }
        }
        const auto included=[&](const fs::path& path) {
            return scope.empty() || fold(path.lexically_relative(catalog->root).generic_wstring()).starts_with(scope);
        };
        const auto words = terms(input);
        const bool scanContent = !store || words.empty() || std::ranges::any_of(input, [](wchar_t ch) {
            return ch >= 0x3000;
        });
        std::map<fs::path, int> ranked;
        if (store) {
            const auto indexed = store.matches(words);
            for (std::size_t i = 0; i < indexed.size(); ++i)
                if (files.contains(indexed[i]) && included(indexed[i])) ranked[indexed[i]] = 65 + static_cast<int>(i);
        }
        std::map<fs::path, std::wstring_view> pending;
        for (const auto& draft : drafts) {
            const auto member = catalog->notes.find(draft.path);
            if (member != catalog->notes.end()) pending[member->first] = *draft.text;
        }
        for (const auto& [path, stamp] : catalog->notes) {
            if (cancelled()) return {};
            if (!included(path)) continue;
            if (input.empty()) { ranked[path]=0; continue; }
            const auto draft = pending.find(path);
            if (draft != pending.end()) ranked.erase(path);
            else if (store && !files.contains(path)) continue;
            auto rank = titleRank(fold(path.stem().native()), input, words);
            if (draft != pending.end() || scanContent) {
                std::wstring lower;
                try {
                    lower = draft != pending.end() ? fold(draft->second) : fold(body(path));
                } catch (const std::runtime_error&) { continue; }
                const bool phrase = lower.find(input) != input.npos;
                if (phrase || (!words.empty() && std::ranges::all_of(words, [&](const auto& word) {
                    return lower.find(word) != input.npos;
                }))) rank = std::min(rank, phrase ? 55 : 72);
            }
            if (rank == 1000) continue;
            auto [it, inserted] = ranked.try_emplace(path, rank);
            if (!inserted) it->second = std::min(it->second, rank);
        }
        std::vector<std::pair<int,fs::path>> order;
        for (const auto& [path,rank] : ranked) order.emplace_back(rank,path);
        std::ranges::sort(order);
        std::vector<SearchHit> hits;
        for (const auto& [rank,path] : order) {
            if (hits.size() == 40 || cancelled()) break;
            const auto draft = pending.find(path);
            std::wstring saved;
            try {
                if (draft == pending.end()) saved = body(path);
            } catch (const std::runtime_error&) { continue; }
            const std::wstring_view text = draft != pending.end() ? draft->second : std::wstring_view(saved);
            auto hit = passage(path, catalog->root, text, input, words);
            if (hit.position >= 0) {
                if (store && draft == pending.end()) hit.heading = store.heading(files.at(path), hit.position);
                else {
                    for (const auto& [position, label] : headingsFor(text)) {
                        if (position > hit.position) break;
                        hit.heading = label;
                    }
                }
            }
            hits.push_back(std::move(hit));
        }
        return hits;
    }
};
}

std::vector<std::pair<long, long>> findNoteText(std::wstring_view text, std::wstring_view query) {
    if (query.empty()) return {};
    const auto haystack = fold(text);
    const auto needle = fold(query);
    std::vector<std::pair<long, long>> result;
    for (auto at = haystack.find(needle); at != haystack.npos; at = haystack.find(needle, at+needle.size()))
        result.emplace_back(static_cast<long>(at), static_cast<long>(at+needle.size()));
    return result;
}

void SearchHit::previewStart(std::wstring_view text) {
    excerpt=text.substr(0,1100);
    snippet=summaryText(text.substr(0,150));
}

void VaultSearch::setVault(HWND notifyWindow, UINT message, const fs::path& root) {
    std::lock_guard guard(lock_);
    ++vaultGeneration_;
    ++queryGeneration_;
    root_ = root;
    window_ = notifyWindow;
    message_ = message;
    scan_.reset();
    dirty_.clear();
    query_.reset();
    results_.reset();
    if (!worker_.joinable()) worker_ = std::jthread([this](std::stop_token stop) { run(stop); });
    ready_.notify_one();
}

void VaultSearch::reconcile(VaultRevision revision) {
    std::lock_guard guard(lock_);
    if (root_.empty() || !revision || revision->rootOnly || revision->root != root_) return;
    scan_ = std::move(revision);
    ready_.notify_one();
}

void VaultSearch::changed(fs::path path) {
    std::lock_guard guard(lock_);
    if (root_.empty()) return;
    if (std::ranges::find(dirty_,path) == dirty_.end()) dirty_.push_back(std::move(path));
    ready_.notify_one();
}

unsigned VaultSearch::query(std::wstring text, std::vector<SearchDraft> drafts) {
    std::lock_guard guard(lock_);
    query_ = Query{++queryGeneration_, std::move(text), std::move(drafts)};
    ready_.notify_one();
    return queryGeneration_;
}

std::optional<SearchResults> VaultSearch::takeResults() {
    std::lock_guard guard(lock_);
    auto result = std::move(results_);
    results_.reset();
    return result;
}

void VaultSearch::run(std::stop_token stop) {
    Index index;
    unsigned indexedGeneration = 0;
    while (!stop.stop_requested()) {
        std::unique_lock guard(lock_);
        if (!ready_.wait(guard, stop, [&] {
            return indexedGeneration != vaultGeneration_ || scan_ || (index.ready() && (query_ || !dirty_.empty()));
        })) break;
        const unsigned generation = vaultGeneration_;
        auto fullScan = std::exchange(scan_, {});
        std::vector<fs::path> changes;
        if (fullScan || (generation == indexedGeneration && index.ready())) changes.swap(dirty_);
        guard.unlock();

        if (indexedGeneration != generation) {
            indexedGeneration = generation;
            index.reset();
        }
        const auto cancelled = [&] { return stop.stop_requested() || generation != vaultGeneration_; };
        if (fullScan || !changes.empty()) index.reconcile(fullScan, changes, cancelled);

        guard.lock();
        if (!index.ready() || cancelled() || scan_ || !dirty_.empty() || !query_) continue;
        auto request = std::exchange(query_, {});
        guard.unlock();
        const auto input = compact(fold(request->text));
        SearchResults results{request->generation, index.search(input, request->drafts, cancelled)};
        guard.lock();
        if (generation == vaultGeneration_ && request->generation == queryGeneration_) {
            results_ = std::move(results);
            PostMessageW(window_,message_,0,0);
        }
    }
}
