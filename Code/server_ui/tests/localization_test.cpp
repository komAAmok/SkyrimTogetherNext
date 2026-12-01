// localization_test.cpp - acceptance tests for serverui::l10n.
// Plain CHECK macro, no gtest. Returns non-zero on the first failure.
//
// The real risk this guards is a table that compiles but reads wrong: a key
// added to the enum and forgotten in one table (blank label), a translation
// saved with the wrong encoding (garbage glyphs), or a format string whose
// placeholders drifted from the arguments the draw layer passes. None of those
// are visible to the compiler.

#include "../src/i18n/Localization.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

using namespace serverui::l10n;

namespace
{
#define CHECK(cond)                                                                        \
    do                                                                                     \
    {                                                                                      \
        if (!(cond))                                                                       \
        {                                                                                  \
            std::fprintf(stderr, "CHECK FAILED %s:%d  %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                                  \
        }                                                                                  \
    } while (false)

// Accepts only well-formed UTF-8, and rejects overlong forms and surrogates.
// An empty string passes: emptiness is asserted separately so the failure names
// the table rather than the encoding.
bool IsValidUtf8(const char* apText)
{
    const auto* bytes = reinterpret_cast<const unsigned char*>(apText);
    size_t i = 0;
    while (bytes[i] != 0)
    {
        const unsigned char lead = bytes[i];
        size_t extra = 0;
        unsigned int codePoint = 0;

        if (lead < 0x80)
        {
            ++i;
            continue;
        }
        if ((lead & 0xE0) == 0xC0)
        {
            extra = 1;
            codePoint = lead & 0x1F;
        }
        else if ((lead & 0xF0) == 0xE0)
        {
            extra = 2;
            codePoint = lead & 0x0F;
        }
        else if ((lead & 0xF8) == 0xF0)
        {
            extra = 3;
            codePoint = lead & 0x07;
        }
        else
        {
            return false;
        }

        for (size_t k = 1; k <= extra; ++k)
        {
            const unsigned char next = bytes[i + k];
            if ((next & 0xC0) != 0x80)
                return false;
            codePoint = (codePoint << 6) | (next & 0x3F);
        }

        const bool overlong = (extra == 1 && codePoint < 0x80) ||
            (extra == 2 && codePoint < 0x800) || (extra == 3 && codePoint < 0x10000);
        if (overlong || codePoint > 0x10FFFF || (codePoint >= 0xD800 && codePoint <= 0xDFFF))
            return false;

        i += extra + 1;
    }
    return true;
}

size_t CountConversions(const char* apFormat)
{
    size_t count = 0;
    for (const char* at = apFormat; *at != '\0'; ++at)
    {
        if (*at != '%')
            continue;
        if (at[1] == '%')
        {
            ++at; // "%%" is a literal percent, not an argument
            continue;
        }
        ++count;
    }
    return count;
}

void TestTables()
{
    CHECK(LanguageCount() == 2);

    for (size_t language = 0; language < LanguageCount(); ++language)
    {
        const Language lang = LanguageAt(language);
        CHECK(lang != Language::Count);
        CHECK(LanguageName(lang) != nullptr && LanguageName(lang)[0] != '\0');

        for (int i = 0; i < static_cast<int>(Text::Count); ++i)
        {
            const Text key = static_cast<Text>(i);
            const char* text = TrIn(lang, key);
            CHECK(text != nullptr);
            if (text[0] == '\0')
            {
                std::fprintf(stderr, "  empty entry: language %zu, key %d\n", language, i);
                CHECK(false);
            }
            if (!IsValidUtf8(text))
            {
                std::fprintf(stderr, "  invalid utf-8: language %zu, key %d\n", language, i);
                CHECK(false);
            }
        }
    }

    // Out-of-range indexes answer instead of reading past the table.
    CHECK(TrIn(Language::Count, Text::Uptime)[0] == '\0');
    CHECK(LanguageAt(LanguageCount()) == Language::Count);
}

void TestFormatPlaceholders()
{
    // The draw layer passes two arguments to these two keys. A translation with a
    // different number of conversions would read the wrong stack slots.
    const Text formatted[] = {Text::RowsFormat, Text::PacketsInOutFormat};
    for (Text key : formatted)
    {
        const size_t english = CountConversions(TrIn(Language::English, key));
        CHECK(english == 2);
        for (size_t language = 0; language < LanguageCount(); ++language)
        {
            CHECK(CountConversions(TrIn(LanguageAt(language), key)) == english);
        }
    }
}

void TestSwitching()
{
    // Pin English without touching the saved choice: the machine running the
    // tests may be Chinese, and the assertions below are about behaviour, not
    // about whichever language the operator prefers.
    SetLanguage(Language::English, false);
    CHECK(Current() == Language::English);

    CHECK(std::strcmp(Tr(Text::StateRunning), "Running") == 0);
    CHECK(std::strcmp(Tr(Text::RoleAdmin), "admin") == 0);

    // The English table must stay reachable while another language is live; the
    // model's log lines are built from it regardless of the UI language.
    SetLanguage(Language::ChineseSimplified, false);
    CHECK(Current() == Language::ChineseSimplified);
    CHECK(std::strcmp(TrIn(Language::English, Text::StateRunning), "Running") == 0);

    // A translated label is genuinely different - catches a copy-pasted table.
    CHECK(std::strcmp(Tr(Text::StateRunning), "Running") != 0);

    // Invalid selections are ignored rather than clearing the language.
    SetLanguage(Language::Count, false);
    CHECK(Current() == Language::ChineseSimplified);

    SetLanguage(Language::English, false);
    CHECK(Current() == Language::English);

    CHECK(SettingsPath() != nullptr && SettingsPath()[0] != '\0');
}

} // namespace

int main()
{
    TestTables();
    TestFormatPlaceholders();
    TestSwitching();

    std::printf("all localization checks passed\n");
    return 0;
}
