#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace shapeword::io {

// One font face in an installed font file (a .ttc collection holds several).
struct FontFace {
    std::string family;     // e.g. "Arial"
    std::string style;      // e.g. "Bold Italic"
    std::string full_name;  // e.g. "Arial Bold Italic"
    std::filesystem::path file;
    int index = 0;          // face within the file
};

// The folders the operating system installs fonts into, for all users and the current user.
std::vector<std::filesystem::path> system_font_directories();

// Reads the names of every .ttf, .otf, .ttc and .otc font in `directories` (and their subfolders),
// sorted by family and style. Only the small name table of each file is read. Unreadable files are
// skipped.
std::vector<FontFace> scan_fonts(const std::vector<std::filesystem::path>& directories);

// scan_fonts(system_font_directories()), scanned once and then cached.
const std::vector<FontFace>& installed_fonts();

// Reads the installed fonts again, after a font file was added. References and pointers into
// installed_fonts() from before are no longer valid.
void rescan_installed_fonts();

// Finds a face by full name ("Arial Bold"), family ("Arial", preferring its regular style),
// family plus style, or file name ("arialbd" or "arialbd.ttf"); case, spaces and hyphens are
// ignored. With an empty request, picks a common sans-serif font. Returns null if nothing matches.
const FontFace* find_font(const std::vector<FontFace>& fonts, std::string_view request);

}  // namespace shapeword::io
