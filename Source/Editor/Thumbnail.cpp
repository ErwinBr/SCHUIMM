#include "Editor/Thumbnail.h"
#include <algorithm>

namespace schuimm::editor::visual {
Image thumbnail(const Image& image,RectI source,int size)
{
    if (size<1 || source.width<1 || source.height<1 || source.x<0 || source.y<0 ||
        source.width>image.width()-source.x || source.height>image.height()-source.y) return {};
    const auto most=std::int64_t(std::max(source.width,source.height));
    const Extent2D target{int(std::max<std::int64_t>(1,std::int64_t(source.width)*size/most)),
                          int(std::max<std::int64_t>(1,std::int64_t(source.height)*size/most))};
    auto out=Image::create(target);
    if (!out) return {};
    // The source pixels [from, to) under one target pixel: at least one.
    auto span=[](int i,int from,int count,int sized) {
        const int a=int(std::int64_t(i)*count/sized);
        const int b=int((std::int64_t(i)+1)*count/sized);
        return std::pair{from+a,from+std::max(a+1,b)};
    };
    for (int y=0;y<target.height;++y) {
        const auto [top,bottom]=span(y,source.y,source.height,target.height);
        for (int x=0;x<target.width;++x) {
            const auto [left,right]=span(x,source.x,source.width,target.width);
            std::uint64_t colour[3]{},alpha=0;
            for (int j=top;j<bottom;++j) {
                const auto row=image.row(j);
                for (int i=left;i<right;++i) {
                    const auto* p=&row[std::size_t(i)*4];
                    // Transparent pixels have no say in the colour.
                    for (std::size_t c=0;c<3;++c) colour[c]+=std::uint64_t(p[c])*p[3];
                    alpha+=p[3];
                }
            }
            const auto count=std::uint64_t(bottom-top)*std::uint64_t(right-left);
            const auto pixel=out->pixel(x,y);
            if (alpha) for (std::size_t c=0;c<3;++c) pixel[c]=std::uint8_t((colour[c]+alpha/2)/alpha);
            pixel[3]=std::uint8_t((alpha+count/2)/count);
        }
    }
    return std::move(*out);
}
} // namespace schuimm::editor::visual
