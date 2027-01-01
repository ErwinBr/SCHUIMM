#pragma once
#include "Core/Image/Image.h"
#include "Design.h"
#include "Platform/FileSystem/FileSystem.h"
#include "Resource/Image/ImageEncoder.h"
#include <cstdio>
#include <wx/modalhook.h>

// Shared by the native smoke tests of the design views.
namespace kit {
// A dialog that nobody expects must not block the test.
struct Unexpected final : wxModalDialogHook {
    Unexpected() { Register(); }
    ~Unexpected() override { Unregister(); }
    int Enter(wxDialog* dialog) override
    {
        auto* message=dynamic_cast<wxMessageDialog*>(dialog);
        std::fprintf(stderr,"Unexpected dialog: %s: %s\n",utf8(dialog->GetTitle()).c_str(),message ? utf8(message->GetMessage()).c_str() : "");
        return wxID_CANCEL;
    }
};
inline bool writeImage(const std::string& file, int width, int height, unsigned char tone)
{
    auto image=schuimm::Image::create({width,height});
    if (!image) return false;
    auto data=image->pixels();
    for (std::size_t i=0;i<data.size();i+=4) {
        data[i]=tone;
        data[i+1]=data[i+2]=90;
        data[i+3]=(i/16)%3 ? 255 : 0;
    }
    const auto png=schuimm::encodePng(*image);
    return png && schuimm::fs::writeFileAtomically(file,*png);
}
} // namespace kit
