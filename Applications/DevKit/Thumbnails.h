#pragma once
#include "Animation/Sprite.h"
#include "Core/Image/Image.h"
#include "Editor/Visual.h"
#include <atomic>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <tuple>
#include <vector>
#include <wx/bitmap.h>
#include <wx/timer.h>

class wxDC;
namespace kit {
// Small pictures of sprites for native controls. One worker decodes one image at a time and returns
// all the pictures asked of it, so a large texture page is never kept. The cache is bounded.
class Thumbnails : private wxEvtHandler {
public:
    // `size` is the largest side, in pixels of the screen. `ready` is called when pictures arrive.
    Thumbnails(const schuimm::editor::Session& owner, int size, double scale, std::function<void()> ready);
    ~Thumbnails() override;
    // Null while the picture is on its way, or when it cannot be made.
    const wxBitmap* find(const schuimm::animation::SpriteDefinition& sprite);
    // Draws the picture in the middle of `area`, or a crossed rectangle when there is no drawing.
    void draw(wxDC& dc, const wxRect& area, const std::optional<schuimm::animation::SpriteDefinition>& sprite);
    std::size_t size() const { return kept_.size(); }
private:
    using Key = std::tuple<std::string,std::uint64_t,int,int,int,int>; // File, contents and rectangle.
    struct Entry { wxBitmap picture; bool done = false; std::uint64_t used = 0; };
    struct Batch { std::vector<Key> keys; std::vector<schuimm::Image> pictures; };
    void start();
    void receive();
    const schuimm::editor::Session& owner_;
    const int size_;
    const double scale_;
    std::function<void()> ready_;
    std::map<Key,Entry> kept_;
    std::uint64_t clock_ = 0;
    std::future<Batch> job_;
    std::shared_ptr<std::atomic_bool> stop_ = std::make_shared<std::atomic_bool>(false);
    wxTimer poll_;
};
} // namespace kit
