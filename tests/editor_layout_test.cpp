#include "ui.h"
#include "editor_view.h"
#include "link_edit.h"
#include <shellapi.h>
#include <shlobj.h>
#include <sstream>
#include <iomanip>

#include <cmath>
#include <chrono>
#include <iostream>
#include <fstream>
#include <stdexcept>

namespace {
void check(bool value, const char* what) {
    if (!value) throw std::runtime_error(what);
}
}

// Exercise real DirectWrite layout without a visible window or a user's vault.
struct EditorLayoutTest {
    HWND parent = CreateWindowW(L"STATIC", L"", WS_POPUP, 0, 0, 800, 600, nullptr,
                                nullptr, GetModuleHandleW(nullptr), nullptr);
    MarkdownPreview preview;
    EditorSurface surface;
    EditorView view;

    EditorLayoutTest() {
        check(parent, "Parent creation failed");
        check(surface.create(parent, GetModuleHandleW(nullptr)), "Editor creation failed");
        view.bind(preview,
            [](WPARAM) { return false; }, [] {}, [](long) { return false; }, [] {}, [] {});
        surface.present(&view);
        view.width_ = 330;
        view.height_ = 300;
    }
    ~EditorLayoutTest() { DestroyWindow(parent); }

    void load(std::wstring_view source) {
        view.load(source);
        view.ensureLayout();
    }

    void visible() {
        const auto top = view.offset_ / view.scale();
        for (const auto& row : view.lines_)
            if (row.bottom > top && row.top < top + view.page())
                check(!row.pending, "Unmeasured visible row");
    }

    void finish() {
        for (int i = 0; view.hasLayoutWork() && i < 10000; ++i) view.layoutSlice();
        check(!view.hasLayoutWork(), "Idle layout did not converge");
        visible();
    }

    void compare() {
        finish();
        // A fresh parser, new cells and an eager measurement of every
        // variable-height row form the reference, independent of reuse.
        EditorLayoutTest reference;
        auto& fresh = reference.view;
        fresh.width_ = view.width_;
        fresh.setLivePreview(view.live_);
        reference.load(view.text_);
        fresh.restoreSelection(view.saveSelection());
        fresh.ensureLayout();
        float top = 0;
        check(view.lines_.size() == fresh.lines_.size(), "Row count");
        for (auto& row : fresh.lines_) {
            float height = fresh.compactFenceHeight(row);
            if (!height) height = fresh.rowNeedsMeasurement(row)
                ? fresh.measureRow(fresh.layoutCells(row)) : fresh.lineHeight;
            row.top = top;
            top += height;
            row.bottom = top;
        }
        for (std::size_t i = 0; i < view.lines_.size(); ++i) {
            const auto& a = view.lines_[i];
            const auto& b = fresh.lines_[i];
            if (a.top != b.top || a.bottom != b.bottom || a.start != b.start || a.end != b.end)
                std::cerr << "live=" << view.live_ << " row=" << i << " actual=" << a.start << ","
                          << a.end << "," << a.top << "," << a.bottom << " expected=" << b.start
                          << "," << b.end << "," << b.top << "," << b.bottom << '\n';
            check(!a.pending && a.start == b.start && a.end == b.end &&
                  a.top == b.top && a.bottom == b.bottom, "Stale row geometry");
            const auto y = (a.top + a.bottom) / 2;
            check(view.hit(74, y) == fresh.hit(74, y), "Stale hit test");
            const auto caret = view.caretAt(a.start);
            const auto other = fresh.caretAt(a.start);
            check(caret.x == other.x && caret.y == other.y, "Stale source mapping");
        }
    }

    void editSequence(bool live) {
        view.setLivePreview(live);
        load(L"start\r**paragraph**\r> [!note] title\r> line\r\rA | B\r--- | ---\r1 | 2\r"
             L"\r~~~css\rbody { color: red; }\r~~~\rEnd");
        compare();
        for (auto text : {L"Some longer text with **format** and enough words to wrap",
                          L"Short", L"## Heading", L"", L"line", L"---", L"plain",
                          L"~~~js", L"plain", L"one\rtwo", L"#tags", L"normal"}) {
            const auto end = static_cast<long>(view.snapshot().find(L'\r'));
            view.restoreSelection({0, end});
            view.replace(text);
            compare();
        }
        view.restoreSelection({2,2});
        view.replace(L"abc");
        compare();
        SendMessageW(view.window(), WM_UNDO, 0, 0);
        compare();
        SendMessageW(view.window(), EM_REDO, 0, 0);
        compare();
    }

    // Isolate DirectWrite and row positioning from painting, search and file IO.
    void dragSelection(bool profile = false) {
        view.setLivePreview(true);
        std::wstring body = L"intro\r**Formatted** words\r";
        for (int i = 0; i < (profile ? 12000 : 12); ++i)
            body += i % 2 ? L"> quoted text\r" : L"- **sample** line\r";
        load(body);
        const auto before = view.revealed_;
        const auto point = [&](int row, int x) {
            return MAKELPARAM(static_cast<int>((view.inset_ + x) * view.scale()),
                static_cast<int>((view.topInset + view.lines_[row].top + 9) * view.scale()));
        };
        const auto input = [&](UINT event, int row, int x) {
            SendMessageW(view.window(), event, event == WM_LBUTTONUP ? 0 : MK_LBUTTON, point(row, x));
            view.ensureLayout();
        };
        input(WM_LBUTTONDOWN, 1, 5);
        check(view.dragging_, "Missing drag capture");
        const auto anchor = view.saveSelection().anchor;
        const auto start = std::chrono::steady_clock::now();
        int changes = 0;
        for (int i = 0; i < 80; ++i) {
            const auto previous = view.revealed_;
            input(WM_MOUSEMOVE, 2 + i % 8, 74);
            if (view.revealed_ != previous) ++changes;
        }
        if (profile) {
            std::cout << "80 moves, " << changes << " reveal changes, "
                      << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count()
                      << " ms excluding paint\n";
        } else {
            check(view.revealed_ == before && !changes, "Drag changed preview geometry");
        }
        const auto selected = view.saveSelection();
        check(selected.anchor == anchor && selected.caret > anchor, "Drag lost selection");
        input(WM_LBUTTONUP, 9, 74);
        check(!view.dragging_ && selected == view.saveSelection(), "Release moved selection");
        check(view.revealed_ == preview.reveal(view.selection()) && view.revealed_ != before,
              "Missing final reveal");

        input(WM_LBUTTONDOWN, 1, 40);
        check(view.revealed_.line == -1, "Revealed syntax before click release");
        input(WM_LBUTTONUP, 1, 40);
        check(view.revealed_.line == view.lines_[1].start, "Click did not reveal syntax");
        const auto clicked = view.revealed_;
        input(WM_LBUTTONDOWN, 6, 75);
        input(WM_MOUSEMOVE, 2, 45);
        const auto reverse = view.saveSelection();
        check(reverse.caret < reverse.anchor && view.revealed_ == clicked, "Reverse drag reflow");
        SetCapture(parent);
        view.ensureLayout();
        check(!view.dragging_ && reverse == view.saveSelection() &&
              view.revealed_ == preview.reveal(view.selection()), "Interrupted drag");
        ReleaseCapture();
    }

    void profileSlices(int width) {
        using Clock = std::chrono::steady_clock;
        view.setLivePreview(true);
        std::wstring body = L"intro\r";
        const auto line = std::wstring(width, L'a') + L'\r';
        for (int n = 0; n < 3900000 / width; ++n) body += line;
        load(body);
        std::vector<double> times;
        while (view.hasLayoutWork()) {
            const auto start = Clock::now();
            view.layoutSlice();
            times.push_back(std::chrono::duration<double, std::milli>(Clock::now()-start).count());
        }
        check(!times.empty(), "Missing offscreen rows");
        std::ranges::sort(times);
        std::cout << width << " chars, " << times.size() << " slices, median "
                  << times[times.size()/2] << " ms, max " << times.back() << " ms\n";
    }

    void markupEdits() {
        view.setLivePreview(true);
        load(L"one\rtwo");
        view.restoreSelection({7,0});
        view.toggleMarkup(L"**");
        check(view.snapshot() == L"**one**\r**two**", "Multi-line bold");
        view.toggleMarkup(L"**");
        check(view.snapshot() == L"one\rtwo" && view.saveSelection() == EditorView::Selection{7,0},
              "Multi-line unwrap");
        view.restoreSelection({0,3});
        view.toggleMarkup(L"**");
        view.toggleMarkup(L"*");
        check(view.snapshot() == L"***one***\rtwo", "Nested emphasis");
        view.toggleMarkup(L"**");
        check(view.snapshot() == L"*one*\rtwo", "Remove bold, preserve italic");
        view.toggleMarkup(L"*");
        view.insertLink();
        check(view.snapshot() == L"[one]()\rtwo" && view.saveSelection().caret == 6, "Insert link");
        SendMessageW(view.window(), WM_UNDO, 0, 0);
        check(view.snapshot() == L"one\rtwo", "Undo link");
    }

    void navigationFeatures() {
        view.setLivePreview(true);
        const std::wstring raw=L"# Alpha\r- Root\r  - Child\r    - Leaf\r- Next\r## Detail\rText ^memo\r# Omega\rEnd";
        load(raw);
        check(suggestAnchors(preview,raw,L"N#Det").at(0).target==L"N#Detail","Heading suggestions");
        check(suggestAnchors(preview,raw,L"#^mem").at(0).target==L"#^memo","Block suggestions");
        auto toggle=[&](size_t i){
            check(view.foldAt(-12,view.lines_[i].top+5),"Toggle fold");
            view.ensureLayout();
        };
        toggle(2);
        check(view.lines_.size()==8,"Fold child");
        toggle(1);
        check(view.lines_.size()==7,"Fold parent");
        toggle(0);
        check(view.lines_.size()==3,"Fold heading");
        toggle(0); toggle(1);
        check(view.lines_.size()==8,"Preserve inner fold");
        long at=static_cast<long>(raw.find(L"Leaf"));
        view.restoreSelection({at,at});
        view.ensureLayout();
        check(view.lines_.size()==9 && view.snapshot()==raw,"Reveal search destination");
        load(L"intro\r[[Example|test link]]");
        auto y=view.lines_[1].top+10;
        check(view.linkHit(12,y).has_value() && !view.linkHit(.1f,y) && !view.linkHit(240,y),"Link edge and body");
    }

    void media() {
        namespace fs=std::filesystem;
        auto dir=fs::temp_directory_path()/(L"striker-media-"+std::to_wstring(GetCurrentProcessId()));
        check(fs::create_directory(dir),"Media vault");
        struct Cleanup {
            fs::path dir;
            ~Cleanup(){ std::error_code ec; fs::remove_all(dir,ec); }
        } cleanup{dir};
        fs::create_directory(dir/L".obsidian");
        std::ofstream(dir/L".obsidian"/L"app.json")<<R"({"attachmentFolderPath":"assets"})";
        std::ofstream(dir/L"sample.svg")<<R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 80 40"><rect width="80" height="40" fill="red"/></svg>)";
        EditorImages::Image image;
        image.name=L"sample.svg";
        image.decode(dir,dir);
        check(image.width && image.width==image.height*2 && image.pixels[2]>200,"Decode SVG");
#ifdef _MSC_VER
        std::ostringstream out;
        out<<"%PDF-1.4\n";
        std::vector<std::streamoff> offsets;
        for (auto obj:{"<</Type /Catalog /Pages 2 0 R>>","<</Type /Pages /Count 2 /Kids [3 0 R 4 0 R]>>",
            "<</Type /Page /Parent 2 0 R /Resources <<>> /MediaBox [0 0 80 120]>>",
            "<</Type /Page /Parent 2 0 R /Resources <<>> /MediaBox [0 0 120 80]>>"}) {
            offsets.push_back(out.tellp());
            out<<offsets.size()<<" 0 obj\n"<<obj<<"\nendobj\n";
        }
        auto cross=out.tellp();
        out<<"xref\n0 5\n0000000000 65535 f \n";
        for (auto offset:offsets) out<<std::setw(10)<<std::setfill('0')<<offset<<" 00000 n \n";
        out<<"trailer\n<< /Size 5 /Root 1 0 R >>\nstartxref\n"<<cross<<"\n%%EOF\n";
        std::ofstream(dir/L"sample.pdf",std::ios::binary)<<out.str();
        EditorImages::Image sheet;
        sheet.name=L"sample.pdf#page=2";
        sheet.decode(dir,dir);
        check(sheet.width>sheet.height && sheet.height>0,"Render second PDF page");
#endif
        view.setLivePreview(true);
        view.imageLocation(dir,dir);
        view.edited_=[] {};
        load(L"");
        auto bmp=CreateBitmap(24,24,1,32,nullptr);
        view.insertAttachments(nullptr,bmp);
        DeleteObject(bmp);
        check(view.snapshot().starts_with(L"![[") && view.snapshot().ends_with(L".png]]\r"),"Paste bitmap");
#ifdef _MSC_VER
        check(!fs::is_empty(dir/L"assets"),"Use existing attachment setting");
        auto vault=dir/L"vault";
        fs::create_directory(vault);
        std::ofstream(vault/L"sample.svg")<<"existing";
        view.imageLocation(vault,vault);
        view.attachmentWidth([](auto){return 320u;});
        load(L"");
        std::wstring files=(dir/L"sample.svg").wstring()+L'\0'+(dir/L"sample.pdf").wstring()+L'\0'+(vault/L"sample.svg").wstring()+L'\0';
        auto memory=GlobalAlloc(GHND,sizeof(DROPFILES)+(files.size()+1)*sizeof(wchar_t));
        auto drop=static_cast<DROPFILES*>(GlobalLock(memory));
        drop->pFiles=sizeof(DROPFILES);
        drop->fWide=TRUE;
        memcpy(drop+1,files.c_str(),(files.size()+1)*sizeof(wchar_t));
        GlobalUnlock(memory);
        view.insertAttachments(memory,nullptr);
        GlobalFree(memory);
        check(view.snapshot()==L"![[sample 1.svg|320]]\r![[sample.pdf]]\r![[sample.svg|320]]\r" &&
            fs::file_size(vault/L"sample.svg")==8,"Multi-file import, collision and reuse");
#endif
        load(L"body\r![[sample.pdf#page=2]]\r![[sample.svg]]");
        check(preview.blocks().size()==2 && preview.blocks()[0].kind==MarkdownBlock::Kind::image &&
            preview.blocks()[1].kind==MarkdownBlock::Kind::image,"PDF and SVG blocks");
        const auto top=view.lines_[2].top;
        check(!view.imageAt(3,top+6),"No image menu for a placeholder");
        surface.images_.images_.push_back(std::move(image));
        check(view.imageAt(3,top+6) && !view.imageAt(3,top+1) && !view.imageAt(250,top+6) &&
              !view.imageAt(3,10),"Image menu respects the rendered bounds");
    }

    void graphics() {
        view.setLivePreview(true);
        const std::wstring source=L"$$\rx = \\frac{-b \\pm \\sqrt{b^2-4ac}}{2a}\r$$\r"
            L"~~~mermaid\rflowchart TD\rA[Start] --> B{Ready?}\rB -->|Yes| C(Done)\rB -->|No| D[Wait]\r~~~\rend";
        load(source);
        check(view.lines_.size()==3 && view.lines_[0].graphic && !view.lines_[1].diagram.empty(),"Graphic projection");
        auto& math=*view.lines_[0].graphic;
        check(math.strokes.size()==5 && math.height>45,"Fraction and root layout");
        auto render = [&](const std::wstring& body, bool dark) {
            EditorImages::Image image;
            image.kind = EditorImages::diagramKind(dark);
            image.name = body;
            image.diagram();
            check(image.width > 20 && image.height > 20 && (image.flow || image.pixels.size() == image.width * image.height * 4),
                  "Mermaid scene loaded");
            return image;
        };
        const auto chart = view.lines_[1].diagram;
        auto dark = render(chart, true);
        auto light = render(chart, false);
        check(light.flow && dark.flow, "Native chart for either theme");
        auto branches=render(L"flowchart TD\rA --> B --> C --> E --> F --> G\rA --> D --> G\r"
                             L"H --> F\rD -.-> W\rG -.-> L[\"Long branch for research & development planning\"]",true);
        check(branches.flow && branches.pixels.empty(),"Mixed branches stay native");
        auto wrapped=render(L"flowchart TD\rA[\"Long branch for research & development planning\"]",false);
        auto shortNode=render(L"flowchart TD\rA[Short]",false);
        check(wrapped.flow && wrapped.width<=248 && wrapped.height>shortNode.height,"Wrap long native labels");
        const std::wstring sequence=L"sequenceDiagram\rAlice->>Bob: Hello";
        check(render(sequence,true).pixels != render(sequence,false).pixels, "Fallback theme");
        auto& images = surface.images_;
        images.images_.push_back(std::move(dark));
        images.images_.push_back(std::move(light));
        view.refreshImages();
        check(view.lines_[1].height > 32, "Mermaid measured height");
        auto pos=view.hit(45,view.lines_[1].top+12);
        view.restoreSelection({pos,pos});
        view.ensureLayout();
        check(view.lines_.size()==8 && !view.lines_[1].graphic && view.snapshot()==source,"Reveal Mermaid source");
        view.setLivePreview(false);
        view.ensureLayout();
        check(view.lines_.size()==10 && view.snapshot()==source,"Unchanged graphic source");
        view.setLivePreview(true);
        load(L"~~~mermaid\rgraph LR; A --> B --> A\r~~~\rend");
        check(view.lines_.size()==2 && !view.lines_[0].diagram.empty(),"Cycle projection");
        // Exercise the actual pane, worker notification, reflow and GPU upload.
        MoveWindow(surface.window_, 0, 0, 640, 500, FALSE);
        auto paintDiagram = [&] {
            view.paint();
            check(images.worker_.joinable(), "Visible diagram queued");
            MSG ready{};
            const auto deadline = GetTickCount64()+8000;
            while (!PeekMessageW(&ready, surface.window_, EditorImages::ready, EditorImages::ready, PM_REMOVE)) {
                check(GetTickCount64()<deadline, "Mermaid worker notification");
                Sleep(5);
            }
            DispatchMessageW(&ready);
            view.paint();
            check(!images.worker_.joinable(), "Diagram cached");
        };
        paintDiagram();
        check(images.images_.back().flow && view.lines_[0].height>32, "Cycle drawn");
        for (auto body : {L"sequenceDiagram\rAlice->>Bob: Hello\rBob-->>Alice: Hi",
                          L"flowchart LR\rsubgraph Group\rA --> B\rend\rB --> C",
                          L"classDiagram\rAnimal <|-- Dog",
                          L"stateDiagram-v2\r[*] --> Ready\rReady --> [*]",
                          L"erDiagram\rCUSTOMER ||--o{ ORDER : places",
                          L"pie title Tasks\r\"Open\" : 4\r\"Done\" : 6"}) {
            load(std::wstring(L"~~~Mermaid\r") + body + L"\r~~~\rend");
            check(view.lines_.size()==2 && view.lines_[0].diagram==std::wstring(body)+L"\r",
                  "Mermaid source extraction");
            render(view.lines_[0].diagram, false);
        }
        const std::wstring invalid=L"~~~mermaid\runknown chart\r~~~\rend";
        load(invalid);
        paintDiagram();
        check(view.lines_.size()==4 && !view.lines_[0].drawing() && view.snapshot()==invalid,
              "Invalid diagram retains source");
        load(L"~~~mermaid\rgraph TD\rA --> B");
        check(!view.lines_[0].drawing(),"Unclosed diagram remains code");
        load(L"$$\r\\frac{x}\r$$\rend");
        check(!view.lines_[0].graphic,"Incomplete equation fallback");
        load(L"$$ \\frac{1}{2} $$\rend");
        check(view.lines_[0].graphic && view.lines_[0].graphic->strokes.size()==1,"One-line display math");
        auto cursor=view.hit(45,10);
        view.restoreSelection({cursor,cursor});
        view.ensureLayout();
        check(!view.lines_[0].graphic && view.snapshot()==L"$$ \\frac{1}{2} $$\rend","Edit display math");
    }

    void noteEmbeds() {
        namespace fs=std::filesystem;
        const auto root=fs::temp_directory_path()/(L"striker-embed-"+std::to_wstring(GetCurrentProcessId()));
        check(fs::create_directory(root),"Temporary vault");
        const auto host=root/L"Host.md", target=root/L"Other.md";
        struct Cleanup {
            fs::path host,target;
            ~Cleanup() {
                std::error_code error;
                fs::remove(host,error);
                fs::remove(target,error);
                fs::remove(host.parent_path(),error);
            }
        } cleanup{host,target};
        std::ofstream(host) << "![[Other]]";
        std::ofstream(target) << "---\nstatus: Ready\n---\n# Part\n**bold**\n## Child\n- Task\n# Next\n\nText ^id\n![[Host]]";
        auto vault=VaultCatalog::scan(root,{},[]{return false;});
        const std::wstring source=L"![[Other#Part|Title]]\rafter";
        view.setLivePreview(true);
        load(source);
        check(preview.embeds().size()==1 && preview.embeds().front()==L"Other#Part","Embed marker");
        auto result=loadEmbeds(*vault,host,{L"Other",L"Other#Part",L"Other#^id",L"Host",L"Missing",L"Other#Missing"}, {},{});
        const auto& part=result.at(L"Other#Part")->rows;
        check(part.size()==4 && part.front().heading==1 && part[1].text.text==L"bold" &&
              !part[1].text.runs.empty() && part.back().text.text==L"•  Task","Heading scope and formatting");
        check(result.at(L"Other")->rows.front().text.text==L"Part" &&
              result.at(L"Other")->rows.back().text.text==L"![[Host]]","Exclude frontmatter and bound recursion");
        check(result.at(L"Other#^id")->rows.size()==1 && result.at(L"Other#^id")->rows.front().text.text==L"Text",
              "Block ID range");
        for (auto key:{L"Host",L"Missing",L"Other#Missing"})
            check(!result.at(key)->error.empty(),"Missing embed warning");
        view.setEmbeds(result);
        view.ensureLayout();
        check(view.lines_.size()==6 && view.snapshot()==source && view.lineFor(0)==0,"Read-only display rows");
        check(view.lineLayout(2).front().content->text==L"bold" &&
              view.hit(55,view.lines_[2].top+4)==1,"Embedded hit maps to host");
        const auto link=preview.noteLinkAt(source,1);
        check(link && link->file==L"Other" && link->heading==L"Part","Open original");
        view.restoreSelection({1,1});
        view.ensureLayout();
        check(view.lines_.size()==2 && view.snapshot()==source,"Reveal host marker");
        view.restoreSelection({0,0});
        auto cached=loadEmbeds(*vault,host,preview.embeds(),{},result);
        check(cached.begin()->second==result.at(L"Other#Part"),"Unchanged preview reused");
        EmbedDrafts drafts{{target,std::make_shared<const std::wstring>(L"# Part\rDraft")}};
        view.setEmbeds(loadEmbeds(*vault,host,preview.embeds(),drafts,cached));
        view.ensureLayout();
        check(view.lineLayout(2).front().content->text==L"Draft","Open draft");
        std::ofstream(target) << "# Part\nChanged";
        view.setEmbeds(loadEmbeds(*vault,host,preview.embeds(),{},view.embeds()));
        view.ensureLayout();
        check(view.lineLayout(2).front().content->text==L"Changed","External change");
    }

    void tableKeys() {
        view.setLivePreview(true);
        load(L"---\rflag: true\r---\rbody");
        check(view.toggleAt(std::min(185.f,view.layoutWidth_*.39f)+6,view.lines_[1].top+8) &&
              view.snapshot()==L"---\rflag: false\r---\rbody","Property checkbox");
        check(view.toggleAt(14,view.lines_[2].top+8) &&
              view.snapshot()==L"---\rflag: false\rproperty: \r---\rbody","Add property button");
        load(L"| A | B |\r| --- | --- |\r| 1 | 2 |");
        check(view.lines_.size()==2 && view.moveTableCell(false) && view.selection().cpMin==2,
              "Table at beginning of note");
        const std::wstring source = L"intro\r> | A | B |\r> | --- | --- |\r> | **x** | y |\rend";
        load(source);
        const auto b = static_cast<long>(source.find(L"B"));
        const auto x = static_cast<long>(source.find(L"**x**"));
        view.restoreSelection({b,b});
        check(view.moveTableCell(false) && view.selection().cpMin == x && view.selection().cpMax == x+5,
              "Tab skips divider and selects source");
        check(view.moveTableCell(true) && view.selection().cpMin == b, "Reverse table navigation");
        const auto y = static_cast<long>(source.find(L"y"));
        view.restoreSelection({y,y});
        check(view.moveTableCell(false) && view.snapshot().ends_with(L"y |\r> |  |  |\rend"),
              "Append quoted table row");
        check(view.moveTableCell(false) && view.caretPosition() > y+9, "Move through empty row");
        const auto send = [&](UINT msg, WPARAM key) {
            SendMessageW(view.window(),msg,key,0);
            view.ensureLayout();
        };
        send(WM_CHAR,L'|');
        check(view.snapshot().ends_with(L"> |  | \\| |\rend"),"Typed pipe changes column count");
        send(WM_UNDO,0);
        send(WM_UNDO,0);
        check(view.snapshot() == source,"One undo removes the appended row");
        view.restoreSelection({x,x});
        check(view.editGrid(TableAction::right),"Move formatted column");
        check(view.snapshot().find(L"> | y | **x** |") != source.npos,"Column did not move");
        send(WM_UNDO,0);
        check(view.snapshot() == source && view.caretPosition() == x,"Undo column edit");
        send(WM_CHAR,L'\b');
        check(view.snapshot() == source,"Backspace escaped cell boundary");
        view.restoreSelection({b,b});
        send(WM_CHAR,L'\r');
        check(view.selection().cpMin == y && view.selection().cpMax == y+1,"Enter skips divider");
        load(L"intro\rA | B\r--- | ---\rX | Y");
        view.restoreSelection({6,7});
        send(WM_CHAR,L'\b');
        check(preview.blocks().at(0).columns.size()==2 && view.revealed_.cell,
              "Clearing first header lost a column");
        const auto last = static_cast<long>(view.snapshot().size());
        view.restoreSelection({last,last});
        send(WM_CHAR,L'\b');
        check(view.revealed_.cell && view.revealed_.cell->column == 1,"Clearing final cell");
        load(L"intro\r| A | B |\r| --- | --- |\r| **bold** | This is a long cell with several words to wrap |");
        const auto row = view.lines_.size()-1;
        const auto point = MAKELPARAM(static_cast<int>((view.inset_+15)*view.scale()),
            static_cast<int>((view.topInset+view.lines_[row].top+7)*view.scale()));
        SendMessageW(view.window(),WM_LBUTTONDOWN,MK_LBUTTON,point);
        SendMessageW(view.window(),WM_LBUTTONUP,0,point);
        view.ensureLayout();
        check(view.revealed_.cell && view.lines_.size()==3 && view.lines_[row].height>view.lineHeight,
              "Click should keep wrapped grid visible");
        check(view.lineLayout(row).at(0).content->text == L"**bold**","Expose only active cell Markdown");
        send(WM_CHAR,L'\t');
        check(view.lineLayout(row).at(0).content->text == L"bold","Restore inactive cell formatting");
        compare();
    }

    void nestedBlocks() {
        view.setLivePreview(true);
        load(L"> [!note]\r> 3. [x] done");
        const auto end = static_cast<long>(view.snapshot().size());
        view.restoreSelection({end,end});
        check(view.continueList() && view.snapshot().ends_with(L"\r> 4. [ ] "), "Continue quoted task");
        load(L"> ~~~\r> - literal\r> ~~~");
        const auto literal = static_cast<long>(view.snapshot().rfind(L'\r'));
        view.restoreSelection({literal,literal});
        check(!view.continueList(), "Code sample interpreted as a list");
        const std::wstring body = L"intro\r> [!tip] Title\r> - parent\r>   - [ ] child\r"
            L"> > [!note]- Details\r> > nested body\r> A | B\r> --- | ---\r> one | two\r"
            L"> ~~~css\r> body { color: red; }\r> ~~~\rend";
        load(body);
        using Kind = MarkdownBlock::Kind;
        const auto& root = preview.blocks().at(0);
        check(root.children.size() == 4 && root.children[0].kind == Kind::bullets &&
              root.children[1].kind == Kind::callout && root.children[2].kind == Kind::table &&
              root.children[3].kind == Kind::code, "Mixed callout contents");
        const auto& task = root.children[0].children.at(0);
        const auto mark = body.find(L"[ ]")+1;
        check(task.depth == 2 && task.parent == &root.children[0] &&
              task.rows[0].start + task.rows[0].checkbox == mark, "Nested task source position");
        const auto& code = root.children[3].rows.at(1).cells[0];
        check(code.sourceStart == body.find(L"body {") && !code.syntax.empty(), "Quoted code syntax");
        const auto y = [&](std::wstring_view target) {
            return view.lines_.at(view.lineFor(static_cast<long>(view.snapshot().find(target)))).top + 8;
        };
        const auto count = view.lines_.size();
        check(view.toggleAt(30, y(L"Details")) && view.lines_.size() == count+1, "Open nested callout");
        check(view.toggleAt(48, y(L"child")), "Toggle nested checkbox");
        view.ensureLayout();
        auto expected = body;
        expected[mark] = L'x';
        check(view.snapshot() == expected, "Checkbox changed unrelated text");
        view.restoreSelection({0,0});
        view.replace(L"extra ");
        view.ensureLayout();
        check(!preview.blocks().at(0).children.at(1).collapsed, "Nested fold lost after edit");
        check(view.toggleAt(48, y(L"child")) && view.snapshot() == L"extra " + body,
              "Checkbox after source shift");
    }

    void blockEdits() {
        view.setLivePreview(true);
        load(L"intro\rA | B\r--- | ---\r1 | 2\r\r~~~css\rbody { color: red; }\r~~~\rend");
        const auto replace = [&](std::wstring_view from, std::wstring_view to) {
            const auto start = view.snapshot().find(from);
            check(start != std::wstring_view::npos, "Missing edit target");
            view.restoreSelection({static_cast<long>(start), static_cast<long>(start + from.size())});
            view.replace(to);
            compare();
        };
        for (int i = 0; i < 20; ++i) {
            replace(L"1 | 2", L"**long formatted cell** | 2");
            replace(L"--- | ---", L"not a delimiter");
            replace(L"~~~css", L"~~css");
            replace(L"~~css", L"~~~css");
            replace(L"red;", L"blue;\r  margin: 2px;");
            replace(L"blue;\r  margin: 2px;", L"red;");
            replace(L"not a delimiter", L"--- | ---");
            replace(L"**long formatted cell** | 2", L"1 | 2");
        }
    }

    void run(bool live) {
        view.setLivePreview(live);
        std::wstring content = L"intro\r";
        for (int i = 0; i < 150; ++i)
            content += L"Long **formatted** text [[Note|label]] repeated with " +
                std::to_wstring(i) + L" more words and extra text to wrap.\r";
        const auto mixed = L"# Title\r> [!tip] Test\r> " + content.substr(6, 70) +
            L"\r\r| A | B |\r| --- | --- |\r| x | y |\r\r" + content;
        load(mixed);
        visible();
        check(view.hasLayoutWork(), "Offscreen layout blocked opening");
        compare();
        load(L"new line\r" + mixed);
        check(!view.hasLayoutWork(), "Unchanged suffix lost measured heights");
        compare();
        load(L"~~~js\r" + mixed + L"~~~\r");
        compare();
        load(mixed);
        compare();
        view.setOffset(2700);
        view.ensureLayout();
        const auto anchor = view.lineAt(static_cast<float>(view.offset_ / view.scale()));
        for (float width : {560.f, 214.f, 310.f}) {
            view.width_ = width;
            view.ensureLayout();
            visible();
        }
        compare();
        check(anchor == view.lineAt(static_cast<float>(view.offset_ / view.scale())), "Anchor moved");
        view.setOffset(1e8);
        view.width_ = 195;
        view.ensureLayout();
        visible();
        compare();
        check(view.atBottom(), "Bottom no longer pinned");

        // Jump before a width change has completed. The target paragraph
        // starts offscreen and its neighbours still have estimated heights.
        view.setOffset(0);
        view.width_ = 1700;
        view.ensureLayout();
        view.layoutSlice();
        view.width_ = 190;
        view.ensureLayout();
        const auto target = view.lines_[120].end;
        view.restoreSelection({target, target});
        view.revealCaret();
        view.ensureLayout();
        visible();
        const auto checkCaret = [&] {
            const auto caret = view.caretAt(target);
            const auto y = caret.y - view.offset() / view.scale();
            check(y >= -1 && y + caret.height <= view.page() + 1, "Offscreen caret after jump");
        };
        checkCaret();
        compare();
        checkCaret();
    }
};

int main(int argc, char** argv) try {
    if (argc == 2 && std::string_view(argv[1]) == "--drag") {
        EditorLayoutTest{}.dragSelection(true);
        return 0;
    }
    if (argc == 2 && std::string_view(argv[1]) == "--profile") {
        for (int width : {120, 65000, 130000}) EditorLayoutTest{}.profileSlices(width);
        return 0;
    }
    EditorLayoutTest{}.dragSelection();
    EditorLayoutTest{}.editSequence(true);
    EditorLayoutTest{}.editSequence(false);
    EditorLayoutTest{}.markupEdits();
    EditorLayoutTest{}.nestedBlocks();
    EditorLayoutTest{}.tableKeys();
    EditorLayoutTest{}.navigationFeatures();
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    EditorLayoutTest{}.media();
    EditorLayoutTest{}.graphics();
    CoUninitialize();
    EditorLayoutTest{}.noteEmbeds();
    EditorLayoutTest{}.blockEdits();
    EditorLayoutTest{}.run(true);
    EditorLayoutTest{}.run(false);
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
