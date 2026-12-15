#include "vault_search.h"
#include "note_io.h"
#include "preview.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <set>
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

struct Note {
    std::wstring title, lowerTitle, folder, text, lowerText, headingText;
    std::vector<std::pair<long, std::wstring>> headings;
    fs::file_time_type stamp{};
    std::uintmax_t size{};
};

Note makeNote(const fs::path& path, const fs::path& root, std::wstring text) {
    Note note;
    note.title = path.stem().wstring();
    note.lowerTitle = fold(note.title);
    const auto folder = path.parent_path().lexically_relative(root);
    note.folder = folder == L"." ? std::wstring{} : folder.wstring();
    note.text = editorLines(text);
    note.lowerText = fold(note.text);
    MarkdownPreview markdown(false);
    markdown.update(note.text);
    const auto& lines = markdown.lines();
    for (std::size_t i = 0; i < lines.size(); ++i) {
        const auto& line = lines[i];
        if (!line.heading && !(line.paragraph && i + 1 < lines.size() && lines[i + 1].setextUnderline))
            continue;
        auto label = markdown.formatLine(line).text;
        if (label.empty()) continue;
        note.headingText += label + L' ';
        note.headings.emplace_back(line.start, std::move(label));
    }
    return note;
}

// Use the system SQLite DLL so the portable Windows build has no extra files.
struct sqlite3;
struct sqlite3_stmt;
struct Sqlite {
    HMODULE module = LoadLibraryExW(L"winsqlite3.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    sqlite3* db{};
    int (*open)(const char*, sqlite3**){};
    int (*close)(sqlite3*){};
    int (*exec)(sqlite3*, const char*, int(*)(void*, int, char**, char**), void*, char**){};
    int (*prepare)(sqlite3*, const char*, int, sqlite3_stmt**, const char**){};
    int (*bind)(sqlite3_stmt*, int, const void*, int, void(*)(void*)){};
    int (*step)(sqlite3_stmt*){};
    int (*finalize)(sqlite3_stmt*){};
    const void* (*column)(sqlite3_stmt*, int){};

    Sqlite() {
        if (!module) return;
        const auto symbol = [this](auto& value, const char* name) {
            const auto ptr = GetProcAddress(module, name);
            static_assert(sizeof(value) == sizeof(ptr));
            std::memcpy(&value, &ptr, sizeof(ptr));
            return value != nullptr;
        };
        if (!symbol(open, "sqlite3_open") || !symbol(close, "sqlite3_close") ||
            !symbol(exec, "sqlite3_exec") || !symbol(prepare, "sqlite3_prepare_v2") ||
            !symbol(bind, "sqlite3_bind_text16") || !symbol(step, "sqlite3_step") ||
            !symbol(finalize, "sqlite3_finalize") || !symbol(column, "sqlite3_column_text16")) return;
        if (open(":memory:", &db) != 0 || exec(db,
            "CREATE VIRTUAL TABLE notes USING fts5(path UNINDEXED, title, headings, body, prefix='2 3');",
            nullptr, nullptr, nullptr) != 0) {
            if (db) close(db);
            db = nullptr;
        }
    }
    ~Sqlite() {
        if (db) close(db);
        if (module) FreeLibrary(module);
    }
    Sqlite(const Sqlite&) = delete;
    Sqlite& operator=(const Sqlite&) = delete;

    void remove(const fs::path& path) {
        sqlite3_stmt* stmt{};
        if (db && prepare(db, "DELETE FROM notes WHERE path=?;", -1, &stmt, nullptr) == 0) {
            bind(stmt, 1, path.c_str(), -1, nullptr);
            step(stmt);
            finalize(stmt);
        }
    }
    void insert(const fs::path& path, const Note& note) {
        sqlite3_stmt* stmt{};
        if (db && prepare(db, "INSERT INTO notes(path,title,headings,body) VALUES (?,?,?,?);",
                          -1, &stmt, nullptr) == 0) {
            bind(stmt, 1, path.c_str(), -1, nullptr);
            bind(stmt, 2, note.title.c_str(), -1, nullptr);
            bind(stmt, 3, note.headingText.c_str(), -1, nullptr);
            bind(stmt, 4, note.text.c_str(), -1, nullptr);
            step(stmt);
            finalize(stmt);
        }
    }
    std::vector<fs::path> matches(const std::vector<std::wstring>& words) {
        std::vector<fs::path> result;
        sqlite3_stmt* stmt{};
        if (!db || words.empty() || prepare(db,
            "SELECT path FROM notes WHERE notes MATCH ? ORDER BY bm25(notes,0,10,4,1) LIMIT 160;",
            -1, &stmt, nullptr) != 0) return result;
        std::wstring query;
        for (const auto& word : words) {
            if (!query.empty()) query += L" AND ";
            query += L"\"" + word + L"\"*";
        }
        bind(stmt, 1, query.c_str(), -1, nullptr);
        while (step(stmt) == 100) {
            if (const auto path = static_cast<const wchar_t*>(column(stmt, 0))) result.emplace_back(path);
        }
        finalize(stmt);
        return result;
    }
};

int titleRank(const Note& note, std::wstring_view query, const std::vector<std::wstring>& words) {
    if (note.lowerTitle == query) return 0;
    if (note.lowerTitle.starts_with(query)) return 10;
    if (note.lowerTitle.find(query) != query.npos) return 18;
    if (!words.empty() && std::ranges::all_of(words, [&](const auto& word) {
            return note.lowerTitle.find(word) != query.npos;
        })) return 25;
    if (query.size() < 2 || query.size() > 100 || note.lowerTitle.size() > 260) return 1000;
    std::size_t at = 0;
    int skipped = 0;
    for (const auto ch : query) {
        if (ch == L' ') continue;
        const auto next = note.lowerTitle.find(ch, at);
        if (next == query.npos) { at = query.npos; break; }
        skipped += static_cast<int>(next - at);
        at = next + 1;
    }
    if (at != query.npos && skipped <= 8) return 31 + skipped;
    // A single missing, inserted, substituted, or swapped letter is common
    // when recalling a filename. Limit this to reasonably similar lengths.
    const auto& name = note.lowerTitle;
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

SearchHit passage(const fs::path& path, const Note& note, std::wstring_view query,
                  const std::vector<std::wstring>& words) {
    SearchHit hit{path, note.title, note.folder, {}, {}, {}, {}, -1};
    std::size_t best = note.lowerText.find(query);
    std::size_t length = best == note.text.npos ? 0 : query.size();
    int bestScore = 0;
    if (!length) {
        for (const auto& word : words) {
            std::size_t at = 0;
            for (int attempt = 0; attempt < 30; ++attempt) {
                at = note.lowerText.find(word, at);
                if (at == note.text.npos) break;
                const auto nearby = std::wstring_view(note.lowerText).substr(at > 52 ? at-52 : 0, 155);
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
    const auto center = best == note.text.npos ? std::size_t{0} : best;
    const auto from = center > 68 ? center - 68 : 0;
    hit.snippet = compact(std::wstring_view(note.text).substr(from, 150));
    if (from) hit.snippet.insert(0, L"…");
    const auto boundary = center ? note.text.rfind(L'\r', from) : note.text.npos;
    const auto excerptStart = boundary != note.text.npos && center-boundary < 420 ? boundary+1 : from;
    hit.excerpt = note.text.substr(excerptStart, 1100);
    hit.excerptStart = static_cast<long>(excerptStart);
    if (best != note.text.npos) {
        hit.position = static_cast<long>(best);
        hit.matched = note.text.substr(best, length);
        const auto heading = std::ranges::upper_bound(note.headings, hit.position, {},
                                                      &std::pair<long,std::wstring>::first);
        if (heading != note.headings.begin()) hit.heading = (heading-1)->second;
    }
    return hit;
}

bool isWithin(const fs::path& file, const fs::path& root) {
    const auto rel = file.lexically_relative(root);
    return !rel.empty() && !rel.is_absolute() && *rel.begin() != L"..";
}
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

void VaultSearch::setVault(HWND notifyWindow, UINT message, const fs::path& root) {
    std::lock_guard guard(lock_);
    ++vaultGeneration_;
    ++queryGeneration_;
    root_ = root;
    window_ = notifyWindow;
    message_ = message;
    scan_ = true;
    dirty_.clear();
    query_.reset();
    results_.reset();
    if (!worker_.joinable()) worker_ = std::jthread([this](std::stop_token stop) { run(stop); });
    ready_.notify_one();
}

void VaultSearch::refresh() {
    std::lock_guard guard(lock_);
    if (root_.empty()) return;
    scan_ = true;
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
    std::map<fs::path, Note> notes;
    Sqlite sql;
    unsigned indexedGeneration = 0;
    while (!stop.stop_requested()) {
        std::unique_lock guard(lock_);
        if (!ready_.wait(guard, stop, [&] { return scan_ || query_ || !dirty_.empty(); })) break;
        const auto root = root_;
        const unsigned generation = vaultGeneration_;
        const bool fullScan = std::exchange(scan_, false);
        auto changes = std::exchange(dirty_, {});
        guard.unlock();

        if (indexedGeneration != generation) {
            indexedGeneration = generation;
            notes.clear();
            if (sql.db) sql.exec(sql.db, "DELETE FROM notes;", nullptr, nullptr, nullptr);
        }
        const auto cancelled = [&] { return stop.stop_requested() || generation != vaultGeneration_; };
        const auto remove = [&](const auto& path) {
            if (notes.erase(path)) sql.remove(path);
        };
        const auto update = [&](const fs::path& path) {
            if (cancelled() || !isWithin(path, root)) return;
            std::error_code error;
            const auto attributes = GetFileAttributesW(path.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES ||
                (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) ||
                _wcsicmp(path.extension().c_str(), L".md")) {
                remove(path);
                return;
            }
            const auto stamp = fs::last_write_time(path, error);
            const auto size = error ? std::uintmax_t{0} : fs::file_size(path,error);
            if (error) return;
            if (auto it = notes.find(path); it != notes.end() &&
                it->second.stamp == stamp && it->second.size == size) return;
            try {
                auto note = makeNote(path, root, decode(readBytes(path)));
                note.stamp = stamp;
                note.size = size;
                remove(path);
                sql.insert(path,note);
                notes.emplace(path,std::move(note));
            } catch (const std::runtime_error&) {
                remove(path);
            }
        };
        if (fullScan && !root.empty()) {
            std::error_code error;
            std::set<fs::path> seen;
            if (sql.db) sql.exec(sql.db, "BEGIN;", nullptr, nullptr, nullptr);
            fs::recursive_directory_iterator entry(root,fs::directory_options::skip_permission_denied,error);
            for (; !error && entry != fs::recursive_directory_iterator{} && !cancelled();
                 entry.increment(error)) {
                const auto path = entry->path();
                const auto attributes = GetFileAttributesW(path.c_str());
                if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
                    ((attributes & FILE_ATTRIBUTE_DIRECTORY) && path.filename().native().starts_with(L"."))) {
                    entry.disable_recursion_pending();
                    continue;
                }
                if (!(attributes & FILE_ATTRIBUTE_DIRECTORY) && _wcsicmp(path.extension().c_str(),L".md")==0) {
                    seen.insert(path);
                    update(path);
                }
            }
            if (!error && !cancelled()) {
                for (auto i = notes.begin(); i != notes.end();) {
                    if (seen.contains(i->first)) ++i;
                    else { sql.remove(i->first); i=notes.erase(i); }
                }
            }
            if (sql.db) sql.exec(sql.db, "COMMIT;", nullptr, nullptr, nullptr);
        }
        for (const auto& path : changes) update(path);
        if (cancelled()) continue;

        guard.lock();
        if (cancelled() || !query_) continue;
        auto request = std::exchange(query_, {});
        guard.unlock();
        const auto input = compact(fold(request->text));
        if (input.empty()) continue;
        const auto words = terms(input);
        const auto indexed = sql.matches(words);
        const bool scanContent = !sql.db || words.empty() || std::ranges::any_of(input, [](wchar_t ch) {
            return ch >= 0x3000;
        });
        std::map<fs::path, int> ranked;
        for (std::size_t i = 0; i < indexed.size(); ++i) ranked[indexed[i]] = 65 + static_cast<int>(i);
        std::map<fs::path, Note> drafts;
        for (auto& draft : request->drafts)
            if (isWithin(draft.path,root)) drafts.emplace(draft.path,makeNote(draft.path,root,std::move(draft.text)));
        const auto score = [&](const auto& path, const Note& note, bool draft) {
            if (draft) ranked.erase(path);
            auto rank = titleRank(note,input,words);
            if (draft || scanContent) {
                const bool phrase = !input.empty() && note.lowerText.find(input) != input.npos;
                if (phrase || (!words.empty() && std::ranges::all_of(words, [&](const auto& word) {
                    return note.lowerText.find(word) != input.npos;
                }))) rank = std::min(rank, phrase ? 55 : 72);
            }
            if (rank == 1000) return;
            auto [it, inserted] = ranked.try_emplace(path,rank);
            if (!inserted) it->second = std::min(it->second,rank);
        };
        for (const auto& [path,note] : notes) {
            if (cancelled()) break;
            if (!drafts.contains(path)) score(path,note,false);
        }
        for (const auto& [path,note] : drafts) score(path,note,true);
        std::vector<std::pair<int,fs::path>> order;
        for (const auto& [path,rank] : ranked) order.emplace_back(rank,path);
        std::ranges::sort(order);
        SearchResults results{request->generation,{}};
        for (const auto& [rank,path] : order) {
            const auto draft = drafts.find(path);
            const auto original = notes.find(path);
            if (draft != drafts.end()) results.hits.push_back(passage(path, draft->second, input, words));
            else if (original != notes.end()) results.hits.push_back(passage(path, original->second, input, words));
            if (results.hits.size() == 40 || cancelled()) break;
        }
        guard.lock();
        if (generation == vaultGeneration_ && request->generation == queryGeneration_) {
            results_ = std::move(results);
            PostMessageW(window_,message_,0,0);
        }
    }
}
