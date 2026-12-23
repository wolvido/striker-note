#pragma once

#include "file_stamp.h"
#include <map>
#include <string>
#include <vector>

// One connection owned exclusively by the search worker. Only committed files
// enter this store. A failed transaction is discarded by closing the connection.
class SearchStore {
public:
    struct Error { int code; };
    struct Record { std::int64_t id; FileStamp stamp; };
    using Files = std::map<std::filesystem::path, Record>;
    using Headings = std::vector<std::pair<long, std::wstring>>;

    SearchStore() = default;
    ~SearchStore();
    SearchStore(const SearchStore&) = delete;
    SearchStore& operator=(const SearchStore&) = delete;

    Files open(const std::filesystem::path& root);
    void close();
    explicit operator bool() const { return db_ != nullptr; }

    void begin();
    void commit();
    void remove(Record file);
    Record insert(const std::filesystem::path& path, FileStamp stamp,
                  const std::wstring& body, const Headings& headings);
    std::vector<std::filesystem::path> matches(const std::vector<std::wstring>& words);
    std::wstring body(Record file);
    std::wstring heading(Record file, long position);
private:
    Files connect(const std::filesystem::path& path);
    struct sqlite3* db_{};
};
