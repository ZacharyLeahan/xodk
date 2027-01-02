// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// A title's name by its ID, from the TitleMeta.xbx the console holds of it (<xodk/console/saves.hpp>, ParseTitleName,
// ReadTitleName). The .xbx layout ("TitleName=" lines, UTF-16, one for the title or one per language section) follows
// the public description of the dashboard's save system (xboxdevwiki.net, "Xbox Savegame System"). Nothing here is the
// console's own but the two folders' paths, so the parser is tested on the PC (tests/title_names_host).

#include <xodk/console/saves.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <span>
#include <string_view>
#include <vector>
#include <xodk/title/title.hpp>

namespace xodk::console::saves {

namespace {

constexpr const char *TITLE_META_FILE = "TitleMeta.xbx";
constexpr std::string_view TITLE_NAME_KEY = "TitleName";
constexpr std::string_view DEFAULT_SECTION = "default";
constexpr uint16_t BYTE_ORDER_MARK = 0xFEFF;
// A TitleMeta.xbx with a name in every language of the console is under 2 KB; no more than this is read of one.
constexpr size_t MOST_META_FILE_BYTES = 8 * 1024;

using Units = std::span<const uint16_t>;

bool IsLineEnd(uint16_t unit)
{
    return unit == u'\r' || unit == u'\n';
}

// Whether text starts with word (ASCII), compared without regard to the case of its letters.
bool StartsWithWord(Units text, std::string_view word)
{
    if (text.size() < word.size())
        return false;
    for (size_t index = 0; index < word.size(); index++) {
        uint16_t unit = text[index];
        if (unit >= u'A' && unit <= u'Z')
            unit = static_cast<uint16_t>(unit - u'A' + u'a');
        char letter = word[index];
        if (letter >= 'A' && letter <= 'Z')
            letter = static_cast<char>(letter - 'A' + 'a');
        if (unit != static_cast<uint16_t>(letter))
            return false;
    }
    return true;
}

// The value of a "TitleName=value" line, up to the first NUL; empty when line is not one.
Units FindNameValue(Units line)
{
    if (!StartsWithWord(line, TITLE_NAME_KEY) || line.size() <= TITLE_NAME_KEY.size() || line[TITLE_NAME_KEY.size()] != u'=')
        return {};
    Units value = line.subspan(TITLE_NAME_KEY.size() + 1);
    size_t length = 0;
    while (length < value.size() && value[length] != 0)
        length++;
    return value.first(length);
}

// Whether line opens the section called name: "[name]".
bool IsSection(Units line, std::string_view name)
{
    return line.size() >= name.size() + 2 && line[0] == u'[' && StartsWithWord(line.subspan(1), name) && line[name.size() + 1] == u']';
}

}  // namespace

bool ParseTitleName(std::span<const std::byte> file, std::string *name)
{
    // The bytes as UTF-16 units, the low byte first; an odd last byte is no unit.
    std::vector<uint16_t> units(file.size() / 2);
    for (size_t index = 0; index < units.size(); index++)
        units[index] = static_cast<uint16_t>(static_cast<uint16_t>(file[2 * index]) | (static_cast<uint16_t>(file[2 * index + 1]) << 8));
    Units text(units);
    if (!text.empty() && text.front() == BYTE_ORDER_MARK)
        text = text.subspan(1);
    // The three places a name can stand in, in the order they are taken.
    Units inDefaultSection;
    Units beforeSections;
    Units anywhere;
    bool inSection = false;
    bool inDefault = false;
    while (!text.empty()) {
        size_t length = 0;
        while (length < text.size() && !IsLineEnd(text[length]))
            length++;
        Units line = text.first(length);
        text = text.subspan(std::min(text.size(), length + 1));
        if (!line.empty() && line.front() == u'[') {
            inSection = true;
            inDefault = IsSection(line, DEFAULT_SECTION);
            continue;
        }
        Units value = FindNameValue(line);
        if (value.empty())
            continue;
        if (anywhere.empty())
            anywhere = value;
        if (!inSection && beforeSections.empty())
            beforeSections = value;
        if (inDefault && inDefaultSection.empty())
            inDefaultSection = value;
    }
    Units found = !inDefaultSection.empty() ? inDefaultSection : !beforeSections.empty() ? beforeSections : anywhere;
    if (found.empty())
        return false;
    // A name that is too long is cut, between two characters: never inside a surrogate pair.
    if (found.size() > title::TITLE_NAME_CHARACTERS) {
        size_t kept = title::TITLE_NAME_CHARACTERS;
        if (found[kept - 1] >= 0xD800 && found[kept - 1] < 0xDC00)
            kept--;
        found = found.first(kept);
    }
    *name = title::ConvertUtf16ToUtf8(found.data(), found.size());
    return true;
}

bool ReadTitleName(uint32_t titleId, std::string *name)
{
    for (const char *folder : {USER_DATA_FOLDER, TITLE_DATA_FOLDER}) {
        char path[64];
        std::snprintf(path, sizeof(path), "%s%08x\\%s", folder, static_cast<unsigned>(titleId), TITLE_META_FILE);
        std::FILE *file = std::fopen(path, "rb");
        if (file == nullptr)
            continue;
        std::byte bytes[MOST_META_FILE_BYTES];
        size_t count = std::fread(bytes, 1, sizeof(bytes), file);
        std::fclose(file);
        if (ParseTitleName(std::span<const std::byte>(bytes, count), name))
            return true;
    }
    return false;
}

}  // namespace xodk::console::saves
