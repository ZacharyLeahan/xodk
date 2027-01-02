// SPDX-License-Identifier: MIT
// SPDX-FileCopyrightText: 2026 XODK contributors

// Host tests of the names of titles by their IDs (tests/title_names_host/Makefile): the TitleMeta.xbx parser
// (<xodk/console/saves.hpp>, ParseTitleName) on files made up here, byte by byte, and the title ID and name of an XBE's
// certificate (<xodk/title/title.hpp>, ReadXbeTitle) on an XBE header made up here and written to a temporary file.
// Each check prints "title_names_host: PASS name" or "title_names_host: FAIL name" with what it got; the exit status
// is the number of failures.

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>
#include <unistd.h>
#include <xodk/console/saves.hpp>
#include <xodk/title/title.hpp>

namespace saves = xodk::console::saves;

namespace {

int failures = 0;

void Check(const std::string &name, const std::string &got, const std::string &wanted)
{
    if (got == wanted) {
        std::printf("title_names_host: PASS %s\n", name.c_str());
        return;
    }
    failures++;
    std::printf("title_names_host: FAIL %s\n--- got:\n%s\n--- wanted:\n%s\n", name.c_str(), got.c_str(), wanted.c_str());
}

void Check(const std::string &name, bool passed)
{
    Check(name, passed ? "yes" : "no", "yes");
}

// --- TitleMeta.xbx

// UTF-16 units as a file's bytes, the low byte first, after a byte order mark when wanted.
std::vector<std::byte> MakeFile(std::u16string_view text, bool byteOrderMark = true)
{
    std::vector<std::byte> bytes;
    if (byteOrderMark) {
        bytes.push_back(std::byte{0xFF});
        bytes.push_back(std::byte{0xFE});
    }
    for (char16_t unit : text) {
        bytes.push_back(static_cast<std::byte>(unit & 0xFF));
        bytes.push_back(static_cast<std::byte>(unit >> 8));
    }
    return bytes;
}

// The name ParseTitleName finds in bytes, or "(none)".
std::string Parse(const std::vector<std::byte> &bytes)
{
    std::string name = "(untouched)";
    return saves::ParseTitleName(bytes, &name) ? name : name == "(untouched)" ? "(none)" : "(none, name changed)";
}

// What the parser makes of a TitleMeta.xbx: its byte order mark, its line ends, its sections, a name that is too long
// and text that is not UTF-16.
void TestMetaFile()
{
    Check("one line with a byte order mark and CRLF", Parse(MakeFile(u"TitleName=Kart Racer\r\n")), "Kart Racer");
    Check("without a byte order mark", Parse(MakeFile(u"TitleName=Kart Racer\r\n", false)), "Kart Racer");
    Check("without a line end", Parse(MakeFile(u"TitleName=Kart Racer")), "Kart Racer");
    Check("with LF alone", Parse(MakeFile(u"TitleName=Kart Racer\nOther=1\n")), "Kart Racer");
    Check("with CR alone", Parse(MakeFile(u"Other=1\rTitleName=Kart Racer\r")), "Kart Racer");
    Check("after other lines and empty ones", Parse(MakeFile(u"\r\n\r\nVersion=2\r\nTitleName=Kart Racer\r\n")), "Kart Racer");
    Check("the key in other capitals", Parse(MakeFile(u"TITLENAME=Kart Racer\r\n")), "Kart Racer");
    Check("spaces and an equals sign stay in the name", Parse(MakeFile(u"TitleName= A = B \r\n")), " A = B ");
    Check("letters beyond ASCII", Parse(MakeFile(u"TitleName=Caf\u00E9 \u30B2\u30FC\u30E0\r\n")), "Caf\xC3\xA9 \xE3\x82\xB2\xE3\x83\xBC\xE3\x83\xA0");
    Check("a pair of surrogates is one character", Parse(MakeFile(u"TitleName=A\U0001F3AEZ\r\n")), "A\xF0\x9F\x8E\xAEZ");
    const std::u16string languages = u"[default]\r\nTitleName=Kart Racer\r\n[JA]\r\nTitleName=\u30AB\u30FC\u30C8\r\n[DE]\r\nTitleName=Kartrennen\r\n";
    Check("sections: the default section's name", Parse(MakeFile(languages)), "Kart Racer");
    Check("the default section after another", Parse(MakeFile(u"[DE]\r\nTitleName=Kartrennen\r\n[Default]\r\nTitleName=Kart Racer\r\n")), "Kart Racer");
    Check("a name before the sections, when none is the default", Parse(MakeFile(u"TitleName=Kart Racer\r\n[DE]\r\nTitleName=Kartrennen\r\n")),
          "Kart Racer");
    Check("language sections alone: the first one's", Parse(MakeFile(u"[DE]\r\nTitleName=Kartrennen\r\n[FR]\r\nTitleName=Course\r\n")), "Kartrennen");
    Check("a default section without a name: the first name there is", Parse(MakeFile(u"[default]\r\nOther=1\r\n[EN]\r\nTitleName=Kart Racer\r\n")),
          "Kart Racer");
    Check("a section whose name only starts with default is not it",
          Parse(MakeFile(u"[EN]\r\nTitleName=First\r\n[defaults]\r\nTitleName=Second\r\n")), "First");
    Check("no TitleName line", Parse(MakeFile(u"Name=A Save\r\n")), "(none)");
    Check("a key that only starts with TitleName", Parse(MakeFile(u"TitleNameLong=X\r\n")), "(none)");
    Check("an empty name", Parse(MakeFile(u"TitleName=\r\n")), "(none)");
    Check("an empty name, then one in a section", Parse(MakeFile(u"TitleName=\r\n[EN]\r\nTitleName=Kart Racer\r\n")), "Kart Racer");
    Check("an empty file", Parse({}), "(none)");
    Check("a byte order mark alone", Parse(MakeFile(u"")), "(none)");
    Check("one byte", Parse({std::byte{0x54}}), "(none)");
    std::vector<std::byte> odd = MakeFile(u"TitleName=Kart");
    odd.push_back(std::byte{0x41});
    Check("an odd last byte is left out", Parse(odd), "Kart");
    Check("a name ends at a NUL", Parse(MakeFile(std::u16string(u"TitleName=Kart") + char16_t{0} + u"Racer\r\n")), "Kart");
    // UTF-8 text read as UTF-16 has no TitleName line.
    const std::string_view narrow = "TitleName=Kart Racer\r\n";
    std::vector<std::byte> narrowBytes;
    for (char character : narrow)
        narrowBytes.push_back(static_cast<std::byte>(character));
    Check("a file that is not UTF-16", Parse(narrowBytes), "(none)");
    Check("a lone high surrogate becomes U+FFFD", Parse(MakeFile(std::u16string(u"TitleName=A") + char16_t{0xD83C} + u"Z\r\n")), "A\xEF\xBF\xBDZ");
    Check("a lone low surrogate too", Parse(MakeFile(std::u16string(u"TitleName=A") + char16_t{0xDFAE} + u"\r\n")), "A\xEF\xBF\xBD");
    // A name of 50 characters is cut to the 40 an XBE's certificate holds.
    Check("a name that is too long is cut", Parse(MakeFile(u"TitleName=" + std::u16string(50, u'N') + u"\r\n")), std::string(40, 'N'));
    Check("a name of exactly 40 characters stays whole", Parse(MakeFile(u"TitleName=" + std::u16string(40, u'N') + u"\r\n")), std::string(40, 'N'));
    // The 40th and 41st units are one pair: the cut leaves the whole pair out.
    Check("the cut never parts a pair of surrogates", Parse(MakeFile(u"TitleName=" + std::u16string(39, u'N') + u"\U0001F3AEtail\r\n")),
          std::string(39, 'N'));
    std::string kept = "kept";
    Check("a file without a name leaves the caller's text alone", !saves::ParseTitleName(MakeFile(u"Other=1\r\n"), &kept) && kept == "kept");
    // On the PC no E:\UDATA exists: the two files are missing.
    Check("a title without a TitleMeta.xbx has no name", !saves::ReadTitleName(0x12345678, &kept) && kept == "kept");
}

// --- XBE certificates

void WriteValue(std::vector<uint8_t> &bytes, size_t offset, uint32_t value)
{
    std::memcpy(bytes.data() + offset, &value, sizeof(value));
}

// An XBE's headers with a certificate at certificateOffset holding a title ID and a name; the rest is zeros.
std::vector<uint8_t> MakeXbe(size_t size, size_t certificateOffset, uint32_t titleId, std::u16string_view name)
{
    constexpr uint32_t BASE = 0x00010000;
    std::vector<uint8_t> bytes(size);
    std::memcpy(bytes.data(), "XBEH", 4);
    WriteValue(bytes, 0x104, BASE);
    WriteValue(bytes, 0x118, BASE + static_cast<uint32_t>(certificateOffset));
    WriteValue(bytes, certificateOffset + 0x08, titleId);
    for (size_t index = 0; index < name.size(); index++) {
        bytes[certificateOffset + 0x0C + 2 * index] = static_cast<uint8_t>(name[index] & 0xFF);
        bytes[certificateOffset + 0x0C + 2 * index + 1] = static_cast<uint8_t>(name[index] >> 8);
    }
    return bytes;
}

// What ReadXbeTitle reads of bytes written to a file in folder: "ID name", or "(none)".
std::string ReadXbe(const std::filesystem::path &folder, const std::vector<uint8_t> &bytes)
{
    const std::filesystem::path path = folder / "default.xbe";
    std::FILE *file = std::fopen(path.string().c_str(), "wb");
    if (file == nullptr)
        return "(not written)";
    std::fwrite(bytes.data(), 1, bytes.size(), file);
    std::fclose(file);
    xodk::title::XbeTitle title;
    if (!xodk::title::ReadXbeTitle(path.string().c_str(), &title))
        return "(none)";
    char id[16];
    std::snprintf(id, sizeof(id), "%08X ", static_cast<unsigned>(title.id));
    return id + title.name;
}

// The title ID and the name of an XBE's certificate, in the first 4 KB and past them.
void TestXbeTitle()
{
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / ("title_names_host_" + std::to_string(getpid()));
    std::error_code error;
    std::filesystem::remove_all(folder, error);
    const bool made = std::filesystem::create_directories(folder, error);
    Check("a temporary folder for the XBEs", made);
    if (!made)
        return;
    Check("the title ID and the name", ReadXbe(folder, MakeXbe(0x1000, 0x178, 0x584F0064, u"Kart Racer")), "584F0064 Kart Racer");
    Check("a certificate that names no title has its ID", ReadXbe(folder, MakeXbe(0x1000, 0x178, 0x4D530004, u"")), "4D530004 ");
    Check("a certificate past the first 4 KB", ReadXbe(folder, MakeXbe(0x3000, 0x2000, 0xABCD0001, u"Far")), "ABCD0001 Far");
    Check("a name of 40 characters", ReadXbe(folder, MakeXbe(0x1000, 0x178, 1, std::u16string(40, u'N'))), "00000001 " + std::string(40, 'N'));
    std::vector<uint8_t> notXbe = MakeXbe(0x1000, 0x178, 1, u"Kart Racer");
    notXbe[0] = 'Y';
    Check("a file that is no XBE", ReadXbe(folder, notXbe), "(none)");
    std::vector<uint8_t> cut = MakeXbe(0x1000, 0x178, 1, u"A");
    cut.resize(0x170);
    Check("a file that ends before its certificate", ReadXbe(folder, cut), "(none)");
    xodk::title::XbeTitle untouched{7, "kept"};
    Check("a missing file leaves the caller's title alone",
          !xodk::title::ReadXbeTitle((folder / "missing.xbe").string().c_str(), &untouched) && untouched.id == 7 && untouched.name == "kept");
    Check("the file read for its name alone", ReadXbe(folder, MakeXbe(0x1000, 0x178, 2, u"Kart Racer")) == "00000002 Kart Racer" &&
                                                  xodk::title::ReadTitleName((folder / "default.xbe").string().c_str()) == "Kart Racer");
    Check("no name from a missing file", xodk::title::ReadTitleName((folder / "missing.xbe").string().c_str()), "");
    std::filesystem::remove_all(folder);
}

}  // namespace

int main()
{
    TestMetaFile();
    TestXbeTitle();
    std::printf("title_names_host: done, %d failed\n", failures);
    return failures;
}
