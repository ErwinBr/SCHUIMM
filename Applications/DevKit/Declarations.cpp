#include "ResourceDesk.h"
#include "Adventure/GameResource.h"
#include "Core/Common/Identifier.h"
#include "Editor/Inventory.h"
#include "Resource/Font/FontFace.h"

#include <wx/modalhook.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace kit {
using namespace schuimm;
using namespace schuimm::editor;
namespace {
std::string collection(Kind group)
{
    if (group == Kind::Font) return "fonts";
    if (group == Kind::Audio) return "audio";
    return "cursors";
}

std::string checkGame(const Session& session, Kind group, const std::string& id)
{
    const auto& game = session.project().game;
    const auto& model = session.model(game);
    if (!session.index().contains(game) || !model.supported || model.fields.empty() ||
        model.fields.front().type != Value::Object) return "Repair the game definition first.";
    const auto doc = session.documents().find(game);
    if (doc != session.documents().end() && (doc->second->missing || doc->second->conflict))
        return "Resolve the conflict in Game Settings first.";
    const auto path = "/" + collection(group);
    const auto array = std::ranges::find(model.fields, path, &Field::pointer);
    if (array != model.fields.end()) {
        if (array->type != Value::Array && array->type != Value::Null) return "Expected an array at " + path + ".";
        const auto index = static_cast<std::size_t>(array - model.fields.begin());
        if (std::ranges::count(model.fields, index, &Field::parent) >= static_cast<int>(adventure::maxGameEntries))
            return "This collection is full.";
    }
    if (!isValidIdentifier(id)) return "Start the ID with a letter or underscore. Use letters, digits and underscores.";
    for (const auto& [pointer, existing] : model.declarations)
        if (pointer.starts_with(path + "/") && id == existing) return "This ID is already in use in " + path + ".";
    return {};
}

Status checkAsset(const Session& session, const std::string& name)
{
    const auto& project = session.project();
    if (project.assets != ".") {
        if (auto safe = checkChain(path::parent(project.descriptor), project.assets); !safe) return safe;
    }
    if (auto safe = checkChain(project.assetRoot(), name); !safe) return safe;
    const auto stamp = fs::fileStamp(session.absolute(name));
    if (!stamp || *stamp != session.index().at(name).stamp)
        return makeError(ErrorCode::InvalidState, "Asset changed. Refresh the project and try again.");
    return {};
}

// Use the same FreeType face and pixel metrics as the game, without installing
// the imported font into the operating system.
Result<wxBitmap> sampleBitmap(const FontFace& face, int size, const wxString& sample)
{
    auto metrics = face.metrics(size);
    if (!metrics) return std::unexpected(metrics.error());
    constexpr int width = 400, height = 100;
    wxImage image(width, height);
    auto* pixels = image.GetData();
    std::fill_n(pixels, width * height * 3, 255);
    const int baseline = static_cast<int>(std::round((height + metrics->ascender - metrics->descender) / 2));
    float pen = 10;
    std::uint32_t previous = 0;
    for (auto ch : sample) {
        const auto index = face.glyphIndex(static_cast<char32_t>(ch.GetValue()));
        if (previous) pen += face.kerning(previous, index, size);
        auto glyph = face.rasterize(index, size);
        if (!glyph) return std::unexpected(glyph.error());
        const int left = static_cast<int>(std::round(pen)) + glyph->bearingX;
        const int top = baseline - glyph->bearingY;
        for (int y = 0; y < glyph->height; ++y) {
            if (top + y < 0 || top + y >= height) continue;
            for (int x = 0; x < glyph->width; ++x) {
                if (left + x < 0 || left + x >= width) continue;
                auto* pixel = pixels + 3 * ((top + y) * width + left + x);
                const auto alpha = glyph->coverage[static_cast<std::size_t>(y * glyph->width + x)];
                std::fill_n(pixel, 3, static_cast<unsigned char>(*pixel * (255 - alpha) / 255));
            }
        }
        previous = index;
        pen += glyph->advance;
        if (pen >= width) break;
    }
    return wxBitmap(image);
}

class Declaration final : public wxDialog {
public:
    Declaration(wxWindow* parent, const Session& owner, Kind group, const std::string& initial)
        : wxDialog(parent, wxID_ANY, group == Kind::Font ? "New Font" : group == Kind::Audio ? "New Audio" : "New Cursor"),
          session(owner), kind(group)
    {
        const int pad = FromDIP(margin);
        auto* stack = new wxBoxSizer(wxVERTICAL);
        auto* grid = new wxFlexGridSizer(2, FromDIP(gap), FromDIP(gap));
        grid->AddGrowableCol(1);
        id = new wxTextCtrl(this, wxID_ANY);
        property(grid, id, "ID");
        file = new wxChoice(this, wxID_ANY);
        file->SetMinSize(FromDIP(wxSize(305, -1)));
        for (const auto& [name, entry] : session.index())
            if (entry.kind == group || (group == Kind::Image && entry.kind == Kind::Animation)) {
                const auto n = file->Append(text(name));
                if (name == initial || (initial.empty() && n == 0)) file->SetSelection(static_cast<int>(n));
            }
        property(grid, file, "Asset");
        stack->Add(grid, 0, wxEXPAND | wxALL, pad);
        if (group == Kind::Font) {
            size = numericField(this, "16");
            size->SetToolTip("Whole pixels from 1 to 256");
            property(grid, size, "Size (px)");
            sample = new wxTextCtrl(this, wxID_ANY, "What a nice lantern!");
            sample->SetMaxLength(120);
            property(grid, sample, "Preview text");
            bitmap = new wxStaticBitmap(this, wxID_ANY, wxNullBitmap, wxDefaultPosition, wxSize(400, 100));
            stack->Add(bitmap, 0, wxALIGN_CENTER_HORIZONTAL | wxLEFT | wxRIGHT, pad);
            for (auto* control : {sample, size})
                control->Bind(wxEVT_TEXT, [this](wxCommandEvent&) { preview(); });
        } else if (group == Kind::Image) {
            hotspot = new wxPanel(this);
            auto* row = new wxBoxSizer(wxHORIZONTAL);
            for (auto label : {"Hotspot X", "Y"}) {
                row->Add(new wxStaticText(hotspot, wxID_ANY, label), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(gap));
                auto* field = numericField(hotspot, "0");
                field->SetToolTip("Whole pixels from the top left of the image");
                row->Add(field, 1, wxRIGHT, FromDIP(gap));
                if (!x) x = field;
                else y = field;
            }
            hotspot->SetSizer(row);
            stack->Add(hotspot, 0, wxEXPAND | wxLEFT | wxRIGHT, pad);
            clips = new wxPanel(this);
            auto* clipGrid = new wxFlexGridSizer(2, FromDIP(gap), FromDIP(gap));
            clipGrid->AddGrowableCol(1);
            clip = new wxChoice(clips, wxID_ANY);
            property(clipGrid, clip, "Clip");
            clips->SetSizer(clipGrid);
            stack->Add(clips, 0, wxEXPAND | wxLEFT | wxRIGHT, pad);
        }
        hint = new wxStaticText(this, wxID_ANY, "");
        stack->Add(hint, 0, wxEXPAND | wxALL, pad);
        auto* buttons = CreateSeparatedButtonSizer(wxOK | wxCANCEL);
        stack->Add(buttons, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, pad);
        FindWindow(wxID_OK)->SetLabel("Create");
        SetSizer(stack);
        file->Bind(wxEVT_CHOICE, [this](wxCommandEvent&) { changed(); });
        changed();
        CentreOnParent();
        id->SetFocus();
    }

    std::string asset() const { return utf8(file->GetStringSelection()); }

    void changed()
    {
        const auto name = asset();
        const auto it = session.index().find(name);
        wxString message;
        face.reset();
        if (it == session.index().end()) {
            message = "Import a compatible asset in File Explorer first.";
        } else if (!it->second.issue.empty()) {
            message = text(it->second.issue);
        } else if (auto safe = checkAsset(session, name); !safe) {
            message = text(safe.error().message);
        } else if (kind == Kind::Font) {
            auto bytes = fs::readFile(session.absolute(name));
            if (!bytes) message = text(bytes.error().message);
            else {
                auto loaded = FontFace::load(std::move(*bytes), name);
                if (loaded) face.emplace(std::move(*loaded));
                else message = text(loaded.error().message);
            }
        }
        if (kind == Kind::Image) {
            const bool animated = it != session.index().end() && it->second.kind == Kind::Animation;
            hotspot->Show(!animated);
            clips->Show(animated);
            clip->Clear();
            if (message.empty() && animated) {
                const auto& fields = session.model(name).fields;
                for (const auto& f : fields)
                    if (fields[f.parent].pointer == "/clips" && f.type == Value::Object && isValidIdentifier(f.name))
                        clip->Append(text(f.name));
                if (clip->GetCount()) clip->SetSelection(0);
                else message = "Choose an animation with at least one valid clip.";
            }
            if (message.empty()) {
                hint->SetLabel(animated ? text("Each frame’s pivot defines the hotspot.") :
                    text("Image size " + it->second.details + " px. Measure from the top left."));
            }
        }
        FindWindow(wxID_OK)->Enable(message.empty());
        if (!message.empty()) hint->SetLabel(message);
        else if (kind == Kind::Audio) hint->SetLabel("Use the ID to play this recording from a script.");
        if (kind == Kind::Font) preview();
        hint->Wrap(FromDIP(400));
        Fit();
        Layout();
    }

    void preview()
    {
        long pixels = 0;
        if (!face || !size->GetValue().ToLong(&pixels) || pixels < 1 || pixels > adventure::maxFontSize) {
            bitmap->SetBitmap(wxNullBitmap);
            if (face) hint->SetLabel("Choose a size from 1 to 256 pixels.");
            return;
        }
        auto rendered = sampleBitmap(*face, static_cast<int>(pixels), sample->GetValue());
        bitmap->SetBitmap(rendered ? *rendered : wxNullBitmap);
        hint->SetLabel(rendered ? text(face->familyName() + " " + face->styleName()) : text(rendered.error().message));
    }

    std::string error() const
    {
        if (auto issue = checkGame(session, kind, utf8(id->GetValue())); !issue.empty()) return issue;
        const auto it = session.index().find(asset());
        if (it == session.index().end() || !it->second.issue.empty()) return "Select a readable asset.";
        if (auto safe = checkAsset(session, it->first); !safe) return safe.error().message;
        long n = 0, m = 0;
        if (kind == Kind::Font && (!face || !size->GetValue().ToLong(&n) || n < 1 || n > adventure::maxFontSize))
            return "Select a valid font and a size from 1 to 256 pixels.";
        if (kind == Kind::Image) {
            const auto dims = it->second.dimensions;
            if (it->second.kind == Kind::Animation) {
                if (clip->GetSelection() == wxNOT_FOUND) return "Select an animation clip.";
            } else if (!x->GetValue().ToLong(&n) || !y->GetValue().ToLong(&m) ||
                       n < 0 || m < 0 || n >= dims.width || m >= dims.height)
                return "The hotspot must be inside the image.";
        }
        return {};
    }

    bool TransferDataFromWindow() override
    {
        const auto issue = error();
        if (issue.empty()) return true;
        wxMessageBox(text(issue), GetTitle(), wxOK | wxICON_WARNING, this);
        return false;
    }

    Result<std::string> append(Session& owner) const
    {
        if (auto issue = error(); !issue.empty()) return makeError(ErrorCode::InvalidArgument, issue);
        const auto& game = owner.project().game;
        const auto key = collection(kind);
        std::string value = "{\"id\": " + quote(utf8(id->GetValue()));
        long n = 0, m = 0;
        if (kind != Kind::Image) {
            value += ", \"file\": " + quote(asset());
            if (size) {
                size->GetValue().ToLong(&n);
                value += ", \"size\": " + std::to_string(n);
            }
        } else if (owner.index().at(asset()).kind == Kind::Animation) {
            value += ", \"animation\": " + quote(asset()) + ", \"clip\": " + quote(utf8(clip->GetStringSelection()));
        } else {
            x->GetValue().ToLong(&n);
            y->GetValue().ToLong(&m);
            value += ", \"image\": " + quote(asset()) + ", \"hotspot\": [" + std::to_string(n) + ", " + std::to_string(m) + "]";
        }
        value += "}";
        const auto& fields = owner.model(game).fields;
        auto it = std::ranges::find(fields, "/" + key, &Field::pointer);
        const bool create = it == fields.end();
        const auto index = create ? 0u : static_cast<std::size_t>(it - fields.begin());
        const bool replace = !create && it->type == Value::Null;
        const auto count = create ? 0 : std::ranges::count(fields, index, &Field::parent);
        auto status = owner.property(game, index, replace ? Change::Set : Change::Append,
                                     create || replace ? "[" + value + "]" : value, key);
        if (!status) return std::unexpected(status.error());
        return "/" + key + "/" + std::to_string(count) + "/id";
    }

    std::optional<FontFace> face;
    const Session& session;
    Kind kind;
    wxTextCtrl *id = nullptr, *size = nullptr, *sample = nullptr, *x = nullptr, *y = nullptr;
    wxChoice *file = nullptr, *clip = nullptr;
    wxStaticBitmap* bitmap = nullptr;
    wxStaticText* hint = nullptr;
    wxPanel *hotspot = nullptr, *clips = nullptr;
};
} // namespace

void ResourceDesk::newDeclaration(Kind group, const std::string& file)
{
    Declaration dialog(this, *session_, group, file);
    if (dialog.ShowModal() != wxID_OK) return;
    const auto game = session_->project().game;
    if (!show(game)) return;
    auto pointer = dialog.append(*session_);
    if (!pointer) {
        wxMessageBox(text(pointer.error().message), dialog.GetTitle(), wxOK | wxICON_ERROR, this);
        return;
    }
    session_->validate();
    select(game, *pointer);
    openEntry();
    update();
}

bool ResourceDesk::declarationSmoke()
{
    // Use real controls and game buffers without saving changes to ActorDemo.
    struct Input final : wxModalDialogHook {
        std::string expected;
        bool cancel = false, visited = false, pick = false;
        int Enter(wxDialog* window) override
        {
            auto* dialog = dynamic_cast<Declaration*>(window);
            if (!dialog) return wxID_CANCEL;
            if (pick) {
                if (!dialog->file->SetStringSelection(text(expected))) return wxID_CANCEL;
                dialog->changed();
            }
            if (dialog->asset() != expected) return wxID_CANCEL;
            dialog->id->SetValue("1bad");
            if (dialog->error().empty()) return wxID_CANCEL;
            dialog->id->SetValue("test_entry");
            if (dialog->size) {
                dialog->size->SetValue("257");
                if (dialog->error().empty()) return wxID_CANCEL;
                dialog->size->SetValue("22");
                dialog->sample->SetValue("Lantern");
                if (!dialog->bitmap->GetBitmap().IsOk()) return wxID_CANCEL;
            }
            if (dialog->x && dialog->hotspot->IsShown()) {
                dialog->x->SetValue("-1");
                if (dialog->error().empty()) return wxID_CANCEL;
                dialog->x->SetValue("1");
            }
            if (!dialog->error().empty()) return wxID_CANCEL;
            visited = true;
            return cancel ? wxID_CANCEL : wxID_OK;
        }
    } input;
    input.Register();
    const auto& game = session_->project().game;
    if (!show(game)) return false;
    const auto original = session_->source(game);
    auto fail = [&](const char* reason) {
        (void)session_->edit(game, original);
        std::fprintf(stderr, "Explorer declaration test (%s): %s\n", input.expected.c_str(), reason);
        return false;
    };
    for (const auto& file : {"Fonts/NotoSans-Regular.ttf", "Audio/Effects/clang.wav",
                             "Interface/cursor-default.png", "Interface/busy.anim.json"}) {
        input.expected = file;
        const auto group = dropGroup(file);
        if (group == Kind::Other) return fail("no matching drop category");
        const Target categoryKey{{}, {}, group};
        const auto item = project_.rows.at(categoryKey);
        choose(project_, item);
        wxMenu menu;
        contextMenu(menu);
        const auto expected = group == Kind::Font ? "New Font" : group == Kind::Audio ? "New Audio" : "New Cursor";
        if (!menu.GetMenuItemCount() || !menu.FindItemByPosition(0)->GetItemLabelText().StartsWith(expected))
            return fail("missing category menu action");
        input.visited = false;
        input.cancel = true;
        dropResource(file, group);
        if (!input.visited || session_->source(game) != original) return fail("dialog validation or cancellation");
        input.cancel = input.visited = false;
        wxTreeEvent start(wxEVT_TREE_BEGIN_DRAG, files_.tree, files_.rows.at({file, {}}));
        files_.tree->GetEventHandler()->ProcessEvent(start);
        wxRect bounds;
        if (!project_.tree->GetBoundingRect(item, bounds, true)) return fail("category bounds");
        if (!project_.tree->GetClientRect().Contains(bounds.GetPosition() + wxPoint(2, 2)))
            return fail("category outside client area");
        wxTreeEvent end(wxEVT_TREE_END_DRAG, files_.tree);
        end.SetPoint(files_.tree->ScreenToClient(project_.tree->ClientToScreen(bounds.GetPosition() + wxPoint(2, 2))));
        files_.tree->GetEventHandler()->ProcessEvent(end);
        if (!input.visited) return fail("drop missed the dialog");
        if (inFiles() || selected_.property.empty() || !media_.contains(selected_) ||
            media_.at(selected_) != file || !session_->problems().empty() ||
            checkGame(*session_, group, "test_entry").empty()) return fail("created declaration, selection or duplicate ID");
        if (!session_->undo() || session_->source(game) != original) return fail("undo");
        update();
    }
    // Missing and null collections must preserve unrelated pending edits.
    const std::string pending = R"({"version":1,"id":"pending","audio":null})";
    if (!session_->edit(game, pending)) return false;
    input.pick = true;
    for (const auto kind : {Kind::Audio, Kind::Image, Kind::Font}) {
        input.expected = session_->choices(kind).front();
        input.visited = false;
        choose(project_, project_.rows.at({{}, {}, kind}));
        wxMenu menu;
        contextMenu(menu);
        if (!menu.GetMenuItemCount() || !command(menu.FindItemByPosition(0)->GetId())) return fail("category command");
        if (!input.visited || selected_.property != "/" + collection(kind) + "/0/id" ||
            !session_->undo() || session_->source(game) != pending) return fail("missing collection or undo");
    }
    if (!session_->undo() || session_->source(game) != original) return fail("undo");
    session_->validate();
    select(game);
    update();
    return session_->problems().empty();
}
} // namespace kit
