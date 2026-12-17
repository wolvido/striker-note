#include "document_session.h"
#include "vault_catalog.h"

#include <fstream>
#include <iostream>
#include <stdexcept>

namespace fs = std::filesystem;

namespace {
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct Scratch {
    fs::path root = fs::temp_directory_path() /
        (L"StrikerCore-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    Scratch() { check(fs::create_directory(root), "Temporary test directory already exists"); }
    ~Scratch() { std::error_code ec; fs::remove_all(root, ec); }
};

void persistence(const fs::path& path) {
    using Outcome = DocumentSession::Outcome;
    DocumentSession session;
    const std::string original = std::string(utf8Bom) + "first\r\nsecond\nthird";
    std::ofstream(path, std::ios::binary) << original;
    session.loaded(original, decode(original), fileStamp(path).value());
    check(!session.dirty() && !session.due(), "Loaded document is dirty");
    session.edited(0);
    session.edited(600);
    check(session.due() == 1250, "Save did not debounce");
    session.edited(1200);
    session.deferForGesture(1850);
    session.edited(1950);
    check(session.due() == 2000, "Continuous input postponed save indefinitely");
    const auto result = session.flush(path, 2000, [&] {
        session.edited(2001);
        return L"A\r\nsecond\r\nthird";
    });
    check(result == Outcome::written && session.dirty() && session.due() == 2651,
          "An older write cleared a newer edit");
    check(readBytes(path) == std::string(utf8Bom) + "A\r\nsecond\nthird", "Changed BOM or line endings");
    check(session.flush(path, 2651, [] { return L"B\r\nsecond\r\nthird"; }) == Outcome::written,
          "Previous write did not advance baseline");
    check(!session.dirty() && !session.due(), "Successful flush left work pending");
    session.edited(3000);
    std::ofstream(path, std::ios::binary) << "external";
    check(session.flush(path, 3100, [] { return L"C"; }) == Outcome::failed &&
          session.dirty() && !session.error().empty() && readBytes(path) == "external",
          "Conflict did not preserve both versions");
}

void catalog(const fs::path& root) {
    const auto folder = root / L"Folder";
    fs::create_directory(folder);
    fs::create_directory(root / L".obsidian");
    std::ofstream(root / L".obsidian" / L"Config.md") << "ignored";
    std::ofstream(folder / L"A.MD") << "nested";
    std::ofstream(root / L"old.txt") << "ignored";
    const auto running = [] { return false; };
    auto initial = VaultCatalog::scan(root, {}, running);
    check(!initial->partial && initial->notes.size() == 2 &&
          initial->notes.contains(folder / L"a.md"), "Incorrect catalog membership");
    check(VaultCatalog::scan(root, initial, running) == initial, "Unchanged tree rebuilt");
    check(!VaultCatalog::scan(root, initial, [] { return true; }), "Cancelled scan published");
    const auto moved = root.parent_path() / L"Moved";
    fs::rename(root, moved);
    auto failed = VaultCatalog::scan(root, initial, running);
    check(failed->partial && failed->notes == initial->notes, "Failed read erased valid subtree");
    fs::rename(moved, root);
    fs::rename(folder / L"A.MD", root / L"Moved.md");
    auto recovered = VaultCatalog::scan(root, failed, running);
    check(!recovered->partial && recovered->listing(folder)->empty() &&
          recovered->notes.contains(root / L"Moved.md") && !recovered->notes.contains(folder / L"A.md"),
          "Empty folder or move not reconciled");
}
}

int main() try {
    Scratch scratch;
    const auto root = scratch.root / L"Vault";
    fs::create_directory(root);
    persistence(root / L"Note.md");
    catalog(root);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
