#pragma once
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <fstream>
#include <string_view>
#include <vector>
#include <png.h>
#include <turbojpeg.h>

namespace UFlowPlugins::Artwork {
enum class Image { Invalid, UnsupportedSize, Png, Jpeg };
inline bool Fits(unsigned width,unsigned height){
    return width && height && width<=8192 && height<=8192 && uint64_t(width)*height<=16*1024*1024;
}
inline Image Decode(std::string_view bytes){
    if(bytes.starts_with("\x89PNG\r\n\x1a\n")){
        // libpng can finish the pixels before reading IEND. Require the complete file.
        if(!bytes.ends_with(std::string_view("\0\0\0\0IEND\xae\x42\x60\x82",12)))return Image::Invalid;
        png_image png{};png.version=PNG_IMAGE_VERSION;
        struct Release {png_image &image;~Release(){png_image_free(&image);}} release{png};
        if(!png_image_begin_read_from_memory(&png,bytes.data(),bytes.size()))return Image::Invalid;
        if(!Fits(png.width,png.height))return Image::UnsupportedSize;
        png.format=PNG_FORMAT_GA;
        std::vector<unsigned char> pixels(PNG_IMAGE_SIZE(png));
        return png_image_finish_read(&png,nullptr,pixels.data(),0,nullptr)?Image::Png:Image::Invalid;
    }
    if(!bytes.starts_with("\xff\xd8\xff"))return Image::Invalid;
    tjhandle decoder=tjInitDecompress();
    if(!decoder)throw std::runtime_error("Cannot allocate JPEG decoder");
    struct Release {tjhandle decoder;~Release(){tjDestroy(decoder);}} release{decoder};
    const auto *data=reinterpret_cast<const unsigned char*>(bytes.data());
    int w=0,h=0,sampling=0,color=0;
    if(tjDecompressHeader3(decoder,data,bytes.size(),&w,&h,&sampling,&color)!=0)return Image::Invalid;
    if(w<=0 || h<=0)return Image::Invalid;
    if(!Fits(w,h))return Image::UnsupportedSize;
    // DCT scaling reads the complete compressed stream with a small output buffer.
    const int sw=(w+7)/8,sh=(h+7)/8;
    std::vector<unsigned char> pixels(size_t(sw)*sh*3);
    return tjDecompress2(decoder,data,bytes.size(),pixels.data(),sw,0,sh,TJPF_RGB,TJFLAG_STOPONWARNING)==0?Image::Jpeg:Image::Invalid;
}
inline const char *Extension(std::string_view bytes){
    const auto image=Decode(bytes);
    return image==Image::Png?".png":image==Image::Jpeg?".jpg":nullptr;
}
inline bool Usable(const std::filesystem::path &path){
    auto suffix=path.extension().string();
    std::transform(suffix.begin(),suffix.end(),suffix.begin(),[](unsigned char c){return std::tolower(c);});
    if(suffix!=".png" && suffix!=".jpg" && suffix!=".jpeg")return true;
    std::ifstream in(path,std::ios::binary|std::ios::ate);
    if(!in)return true; // An unreadable user file is not a repair target.
    const auto size=in.tellg();
    if(size<0 || size>8*1024*1024)return true;
    std::string bytes(static_cast<size_t>(size),'\0');
    in.seekg(0);if(!in.read(bytes.data(),size))return true;
    // uFlow selects its renderer by filename; valid bytes of the other format cannot be displayed.
    const std::string_view signature=suffix==".png"?"\x89PNG\r\n\x1a\n":"\xff\xd8\xff";
    return bytes.starts_with(signature) && Decode(bytes)!=Image::Invalid;
}
}
