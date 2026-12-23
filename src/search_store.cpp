#include "search_store.h"
#include "note_io.h"
#include "vault_paths.h"

#include <shlobj.h>
#include <cstring>
#include <utility>

namespace fs = std::filesystem;

namespace {
// Keep search available on Windows installations without the system FTS5 module.
struct sqlite3_stmt;
struct Api {
    HMODULE module = LoadLibraryExW(L"winsqlite3.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    int (*open)(const char*, sqlite3**){};
    int (*close)(sqlite3*){};
    int (*exec)(sqlite3*, const char*, int(*)(void*, int, char**, char**), void*, char**){};
    int (*prepare)(sqlite3*, const char*, int, sqlite3_stmt**, const char**){};
    int (*bind)(sqlite3_stmt*, int, const void*, int, void(*)(void*)){};
    int (*bindInt)(sqlite3_stmt*, int, std::int64_t){};
    int (*step)(sqlite3_stmt*){};
    int (*finalize)(sqlite3_stmt*){};
    const void* (*column)(sqlite3_stmt*, int){};
    std::int64_t (*integer)(sqlite3_stmt*, int){};
    std::int64_t (*lastId)(sqlite3*){};

    bool load() {
        if (!module) return false;
        const auto symbol = [this](auto& value, const char* name) {
            const auto ptr = GetProcAddress(module, name);
            static_assert(sizeof(value) == sizeof(ptr));
            std::memcpy(&value, &ptr, sizeof(ptr));
            return value != nullptr;
        };
        return symbol(open, "sqlite3_open") && symbol(close, "sqlite3_close") &&
            symbol(exec, "sqlite3_exec") && symbol(prepare, "sqlite3_prepare_v2") &&
            symbol(bind, "sqlite3_bind_text16") && symbol(bindInt, "sqlite3_bind_int64") &&
            symbol(step, "sqlite3_step") && symbol(finalize, "sqlite3_finalize") &&
            symbol(column, "sqlite3_column_text16") && symbol(integer, "sqlite3_column_int64") &&
            symbol(lastId, "sqlite3_last_insert_rowid");
    }
    bool available = load();
    ~Api() { if (module) FreeLibrary(module); }
};

const Api& api() {
    static const Api instance;
    return instance;
}

void check(int code) {
    if (code) throw SearchStore::Error{code};
}

void execute(sqlite3* db, const char* sql) {
    check(api().exec(db, sql, nullptr, nullptr, nullptr));
}

class Statement {
    sqlite3_stmt* stmt{};
public:
    Statement(sqlite3* db, const char* sql) {
        check(api().prepare(db, sql, -1, &stmt, nullptr));
    }
    ~Statement() { api().finalize(stmt); }
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;
    void bind(int index, std::int64_t value) {
        check(api().bindInt(stmt, index, value));
    }
    void bind(int index, const wchar_t* value) {
        // SQLITE_TRANSIENT: bindings may point at temporary strings.
        check(api().bind(stmt, index, value, -1, reinterpret_cast<void(*)(void*)>(-1)));
    }
    bool next() {
        const int result = api().step(stmt);
        if (result == 100) return true; // SQLITE_ROW
        if (result == 101) return false; // SQLITE_DONE
        throw SearchStore::Error{result};
    }
    std::wstring text(int col) {
        const auto value = static_cast<const wchar_t*>(api().column(stmt, col));
        if (!value) throw SearchStore::Error{11};
        return value;
    }
    std::int64_t number(int col) { return api().integer(stmt, col); }
};

fs::path cachePath(const fs::path& root) {
    fs::path directory;
    if (GetEnvironmentVariableW(L"STRIKER_NOTE_EPHEMERAL", nullptr, 0)) {
        // Automated sessions never use the user's real cache.
        const auto scratch = _wgetenv(L"STRIKER_NOTE_TEST_CACHE");
        if (!scratch || !*scratch) return {};
        directory = scratch;
    } else {
        wchar_t local[MAX_PATH]{};
        if (FAILED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, local))) return {};
        directory = fs::path(local) / L"Striker Note" / L"Search";
    }
    if (!directory.is_absolute() || !pathInVault(directory, root).empty() || samePath(directory, root))
        return {};
    std::error_code ec;
    fs::create_directories(directory, ec);
    if (ec) return {};
    // Stable filename across builds. The full paths are checked against the
    // current catalog on every open. Bump the prefix for incompatible schemas.
    std::uint64_t key = 14695981039346656037ULL;
    for (wchar_t ch : root.native()) key = (key ^ ch) * 1099511628211ULL;
    return directory / (L"v1-" + std::to_wstring(key) + L".sqlite3");
}
}

SearchStore::~SearchStore() { close(); }

void SearchStore::close() {
    if (db_) api().close(std::exchange(db_, nullptr));
}

SearchStore::Files SearchStore::open(const fs::path& root) {
    close();
    if (!api().available) return {};
    const auto path = cachePath(root);
    if (!path.empty()) {
        try {
            return connect(path);
        } catch (Error failure) {
            close();
            // Only a corrupt/non-database cache is disposable. Never remove
            // a busy or temporarily inaccessible index.
            if ((failure.code == 11 || failure.code == 26) && DeleteFileW(path.c_str())) {
                try { return connect(path); } catch (Error) { close(); }
            }
        }
    }
    try { return connect(L":memory:"); } catch (Error) { close(); return {}; }
}

SearchStore::Files SearchStore::connect(const fs::path& path) {
    check(api().open(encode(path.native(), false).c_str(), &db_));
    execute(db_,
        "PRAGMA locking_mode=EXCLUSIVE;"
        "PRAGMA temp_store=MEMORY;"
        "BEGIN IMMEDIATE;"
        "CREATE TABLE IF NOT EXISTS files(id INTEGER PRIMARY KEY, path TEXT UNIQUE, modified INTEGER, size INTEGER);"
        "CREATE VIRTUAL TABLE IF NOT EXISTS notes USING fts5(title, headings, body, prefix='2 3');"
        "CREATE TABLE IF NOT EXISTS headings(file INTEGER, pos INTEGER, label TEXT, PRIMARY KEY(file,pos)) WITHOUT ROWID;"
        "COMMIT;");
    Files result;
    Statement rows(db_, "SELECT path,id,modified,size FROM files");
    while (rows.next())
        result.emplace(rows.text(0), Record{rows.number(1), {rows.number(2), rows.number(3)}});
    return result;
}

void SearchStore::begin() { execute(db_, "BEGIN"); }
void SearchStore::commit() { execute(db_, "COMMIT"); }

void SearchStore::remove(Record file) {
    for (const auto sql : {"DELETE FROM notes WHERE rowid=?", "DELETE FROM headings WHERE file=?",
                           "DELETE FROM files WHERE id=?"}) {
        Statement stmt(db_, sql);
        stmt.bind(1, file.id);
        stmt.next();
    }
}

SearchStore::Record SearchStore::insert(const fs::path& path, FileStamp stamp,
                                         const std::wstring& body, const Headings& headings) {
    Statement file(db_, "INSERT INTO files(path,modified,size) VALUES(?,?,?)");
    file.bind(1, path.c_str());
    file.bind(2, stamp.modified);
    file.bind(3, stamp.size);
    file.next();
    const auto id = api().lastId(db_);
    std::wstring labels;
    for (const auto& [position, label] : headings) {
        labels += label + L' ';
        Statement row(db_, "INSERT INTO headings(file,pos,label) VALUES(?,?,?)");
        row.bind(1, id);
        row.bind(2, position);
        row.bind(3, label.c_str());
        row.next();
    }
    Statement note(db_, "INSERT INTO notes(rowid,title,headings,body) VALUES(?,?,?,?)");
    note.bind(1, id);
    note.bind(2, path.stem().c_str());
    note.bind(3, labels.c_str());
    note.bind(4, body.c_str());
    note.next();
    return {id, stamp};
}

std::vector<fs::path> SearchStore::matches(const std::vector<std::wstring>& words) {
    if (words.empty()) return {};
    std::wstring query;
    for (const auto& word : words) {
        if (!query.empty()) query += L" AND ";
        query += L"\"" + word + L"\"*";
    }
    Statement rows(db_, "SELECT files.path FROM notes JOIN files ON files.id=notes.rowid "
                        "WHERE notes MATCH ? ORDER BY bm25(notes,10,4,1) LIMIT 160");
    rows.bind(1, query.c_str());
    std::vector<fs::path> result;
    while (rows.next()) result.emplace_back(rows.text(0));
    return result;
}

std::wstring SearchStore::body(Record file) {
    Statement row(db_, "SELECT body FROM notes WHERE rowid=?");
    row.bind(1, file.id);
    if (!row.next()) throw Error{11};
    return row.text(0);
}

std::wstring SearchStore::heading(Record file, long position) {
    Statement row(db_, "SELECT label FROM headings WHERE file=? AND pos<=? ORDER BY pos DESC LIMIT 1");
    row.bind(1, file.id);
    row.bind(2, position);
    return row.next() ? row.text(0) : std::wstring{};
}
