#pragma once
#include <juce_graphics/juce_graphics.h>

#include <algorithm>
#include <functional>
#include <string>
#include <vector>

// Messages between the two people, the links in them and the previews of those links. The person who sends a link looks
// it up and sends the preview along, so receiving a link contacts nobody. Everything that arrives is treated as text
// from a stranger: it is cleaned, limited in size, and a picture is decoded only after its dimensions have been read.
namespace chat
{
constexpr int longest = 4000;        // characters in a message
constexpr int longestTitle = 200;
constexpr size_t mostKept = 200;     // messages
constexpr size_t largestPicture = 40000; // bytes of JPEG

struct Card
{
    juce::String title;
    juce::Image image;
};

struct Message
{
    enum class Fate { sending, delivered, failed };
    int number = 0;
    bool mine = false;
    juce::String text;
    Card card;       // of the first link
    Fate fate = Fate::sending; // of mine only
};

struct Link { int start = 0, length = 0; juce::String url; };

// One object without anything nested in it. The parser calls itself for nested values, without a limit of its own.
inline bool isFlat(const juce::String& json)
{
    bool quoted = false, first = true;
    for (auto p = json.getCharPointer(); ! p.isEmpty(); ++p)
    {
        if (quoted) { if (*p == '\\') { ++p; if (p.isEmpty()) return false; } else if (*p == '"') quoted = false; continue; }
        if (*p == '"') quoted = true;
        else if (*p == '[' || (*p == '{' && ! first)) return false;
        else if (*p == '{') first = false;
    }
    return ! quoted && ! first;
}

// Leaves out what would not show or would reorder the text around it.
inline juce::String clean(const juce::String& raw, int limit, bool oneLine = false)
{
    juce::String out;
    int count = 0;
    for (auto p = raw.getCharPointer(); ! p.isEmpty() && count < limit; ++p)
    {
        auto c = *p;
        if (c == '\t' || (oneLine && c == '\n')) c = ' ';
        const bool control = (c < 32 && c != '\n') || (c >= 0x7f && c < 0xa0);
        const bool reorders = (c >= 0x202a && c <= 0x202e) || (c >= 0x2066 && c <= 0x2069) || c == 0x200e || c == 0x200f;
        if (control || reorders) continue;
        out += juce::String::charToString(c);
        ++count;
    }
    return out.trim();
}

inline juce::String host(const juce::String& url)
{
    return url.fromFirstOccurrenceOf("://", false, false).upToFirstOccurrenceOf("/", false, false).upToFirstOccurrenceOf("?", false, false)
              .upToFirstOccurrenceOf("#", false, false).upToFirstOccurrenceOf(":", false, false).toLowerCase();
}

// Only web addresses whose site can be read as written. One with a user name, as in https://bank.com@elsewhere.com, or
// with letters outside ASCII in the site's name stays plain text.
inline bool isWebAddress(const juce::String& url)
{
    if (! url.startsWithIgnoreCase("https://") && ! url.startsWithIgnoreCase("http://")) return false;
    const auto authority = url.fromFirstOccurrenceOf("://", false, false).initialSectionNotContaining("/?#");
    const auto site = host(url);
    return ! authority.containsChar('@') && site.containsChar('.') && ! site.startsWithChar('.') && ! site.endsWithChar('.')
        && site.containsOnly("abcdefghijklmnopqrstuvwxyz0123456789-.") && ! url.containsAnyOf("\\\"<>`{}");
}

inline std::vector<Link> links(const juce::String& text)
{
    std::vector<Link> found;
    const std::u32string all = [&]
    {
        std::u32string s;
        for (auto p = text.getCharPointer(); ! p.isEmpty(); ++p) s += (char32_t) *p;
        return s;
    }();
    const auto space = [](char32_t c) { return c == U' ' || c == U'\n' || c == 0xa0 || c == 0x3000; };
    for (size_t i = 0; i < all.size();)
    {
        if (space(all[i])) { ++i; continue; }
        size_t end = i;
        while (end < all.size() && ! space(all[end])) ++end;
        size_t from = i, to = end;
        i = end;
        while (from < to && juce::String("(<[\"'").containsChar((juce::juce_wchar) all[from])) ++from;
        const auto count = [&](char32_t c) { return std::count(all.begin() + (long) from, all.begin() + (long) to, c); };
        while (from < to && juce::String(".,;:!?'\">]").containsChar((juce::juce_wchar) all[to - 1])) --to;
        // A closing bracket belongs to the address only if it was opened there.
        while (from < to && all[to - 1] == U')' && count(U')') > count(U'(')) --to;
        juce::String word;
        for (size_t n = from; n < to; ++n) word += juce::String::charToString((juce::juce_wchar) all[n]);
        auto url = word;
        for (const auto* bare : {"www.", "youtube.com/", "m.youtube.com/", "youtu.be/"})
            if (word.startsWithIgnoreCase(bare)) { url = "https://" + word; break; }
        if (isWebAddress(url)) found.push_back({(int) from, (int) (to - from), url});
    }
    return found;
}

// A video that YouTube's player can be given: its identifier, and where to start.
struct Video { juce::String id; int start = 0; };
inline Video youtube(const juce::String& url)
{
    auto site = host(url);
    for (const auto* prefix : {"www.", "m.", "music."}) if (site.startsWith(prefix)) { site = site.substring(juce::String(prefix).length()); break; }
    const auto path = url.fromFirstOccurrenceOf("://", false, false).fromFirstOccurrenceOf("/", false, false).upToFirstOccurrenceOf("#", false, false);
    const auto query = path.fromFirstOccurrenceOf("?", false, false);
    const auto value = [&](const juce::String& name)
    {
        for (const auto& part : juce::StringArray::fromTokens(query, "&", {}))
            if (part.startsWith(name + "=")) return part.fromFirstOccurrenceOf("=", false, false);
        return juce::String();
    };
    const auto parts = juce::StringArray::fromTokens(path.upToFirstOccurrenceOf("?", false, false), "/", {});
    Video video;
    if (site == "youtu.be") video.id = parts[0];
    else if (site != "youtube.com" && site != "youtube-nocookie.com") return {};
    else if (parts[0] == "watch") video.id = value("v");
    else if (parts[0] == "shorts" || parts[0] == "live" || parts[0] == "embed") video.id = parts[1];
    if (video.id.length() != 11 || ! video.id.containsOnly("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_")) return {};
    // 90, 90s and 1h2m3s
    auto time = value("t").isNotEmpty() ? value("t") : value("start");
    int number = 0;
    for (auto p = time.getCharPointer(); ! p.isEmpty() && video.start < 360000; ++p)
    {
        if (p.isDigit()) { number = juce::jmin(360000, number * 10 + (int) (*p - '0')); continue; }
        video.start += number * (*p == 'h' ? 3600 : *p == 'm' ? 60 : 1);
        number = 0;
    }
    video.start = juce::jlimit(0, 360000, video.start + number);
    return video;
}

// Width and height as the file states them, without decoding it. JPEG, PNG and GIF; zero for anything else.
inline juce::Point<int> pictureSize(const juce::MemoryBlock& data)
{
    const auto* b = static_cast<const uint8_t*>(data.getData());
    const auto n = data.getSize();
    const auto two = [&](size_t i) { return b[i] << 8 | b[i + 1]; };
    if (n > 24 && std::memcmp(b, "\x89PNG", 4) == 0 && b[16] == 0 && b[20] == 0) return {b[17] << 16 | two(18), b[21] << 16 | two(22)};
    if (n > 10 && std::memcmp(b, "GIF8", 4) == 0) return {b[7] << 8 | b[6], b[9] << 8 | b[8]};
    if (n < 4 || b[0] != 0xff || b[1] != 0xd8) return {};
    for (size_t i = 2; i + 9 < n;)
    {
        if (b[i] != 0xff) return {};
        const int marker = b[i + 1];
        if (marker == 0xff) { ++i; continue; }
        if (marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 && marker != 0xcc) return {two(i + 7), two(i + 5)};
        i += 2 + (size_t) two(i + 2);
    }
    return {};
}

inline juce::Image picture(const juce::MemoryBlock& data, int mostPixels)
{
    const auto size = pictureSize(data);
    if (size.x <= 0 || size.y <= 0 || (juce::int64) size.x * size.y > mostPixels) return {};
    return juce::ImageFileFormat::loadFrom(data.getData(), data.getSize());
}

// Cut to 16:9 around the centre, at the size it is shown on a high-resolution screen.
inline juce::Image thumbnail(const juce::Image& source)
{
    if (! source.isValid()) return {};
    const int width = juce::jlimit(1, 480, source.getWidth()), height = juce::jmax(1, width * 9 / 16);
    juce::Image small(juce::Image::RGB, width, height, true, juce::SoftwareImageType());
    juce::Graphics g(small);
    g.setImageResamplingQuality(juce::Graphics::highResamplingQuality);
    g.drawImage(source, small.getBounds().toFloat(), juce::RectanglePlacement::centred | juce::RectanglePlacement::fillDestination);
    return small;
}

inline juce::String pack(const juce::Image& image)
{
    if (! image.isValid()) return {};
    for (const float quality : {0.75f, 0.5f, 0.3f})
    {
        juce::MemoryOutputStream out;
        juce::JPEGImageFormat format;
        format.setQuality(quality);
        if (format.writeImageToStream(image, out) && out.getDataSize() <= largestPicture) return juce::Base64::toBase64(out.getData(), out.getDataSize());
    }
    return {};
}

inline juce::Image unpack(const juce::String& packed)
{
    if (packed.isEmpty() || (size_t) packed.length() > largestPicture * 4 / 3 + 4) return {};
    juce::MemoryOutputStream out;
    if (! juce::Base64::convertFromBase64(out, packed)) return {};
    const auto data = out.getMemoryBlock();
    if (data.getSize() < 2 || (uint8_t) data[0] != 0xff || (uint8_t) data[1] != 0xd8) return {};
    return picture(data, 1024 * 1024);
}

inline juce::String withoutEntities(const juce::String& html)
{
    juce::String out;
    for (int i = 0; i < html.length();)
    {
        const int end = html[i] == '&' ? html.indexOfChar(i, ';') : -1;
        if (end < 0 || end - i > 10) { out += juce::String::charToString(html[i++]); continue; }
        const auto name = html.substring(i + 1, end);
        juce::juce_wchar c = name == "amp" ? '&' : name == "lt" ? '<' : name == "gt" ? '>' : name == "quot" ? '"' : name == "apos" ? '\'' : name == "nbsp" ? ' ' : 0;
        if (name.startsWithIgnoreCase("#x")) c = (juce::juce_wchar) name.substring(2).getHexValue32();
        else if (name.startsWithChar('#')) c = (juce::juce_wchar) name.substring(1).getIntValue();
        if (c <= 0 || c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) { out += juce::String::charToString(html[i++]); continue; }
        out += juce::String::charToString(c);
        i = end + 1;
    }
    return out;
}

// The title and picture a page offers for previews, from its meta elements, or its title element.
struct Page { juce::String title, image; };
inline Page describe(const juce::String& html)
{
    const auto attribute = [](const juce::String& tag, const juce::String& name) -> juce::String
    {
        for (int at = 0; (at = tag.indexOfIgnoreCase(at, name)) >= 0; at += name.length())
        {
            if (at > 0 && ! juce::CharacterFunctions::isWhitespace(tag[at - 1])) continue;
            const auto rest = tag.substring(at + name.length()).trimStart();
            if (! rest.startsWithChar('=')) continue;
            const auto value = rest.substring(1).trimStart();
            if (value.startsWithChar('"') || value.startsWithChar('\'')) return value.substring(1).upToFirstOccurrenceOf(value.substring(0, 1), false, false);
            return value.initialSectionNotContaining(" \t\r\n>");
        }
        return {};
    };
    Page page;
    for (int at = 0; (at = html.indexOfIgnoreCase(at, "<meta")) >= 0;)
    {
        const int end = html.indexOfChar(at, '>');
        if (end < 0) break;
        const auto tag = html.substring(at + 5, end);
        at = end;
        auto name = attribute(tag, "property");
        if (name.isEmpty()) name = attribute(tag, "name");
        const auto content = withoutEntities(attribute(tag, "content"));
        if (name.equalsIgnoreCase("og:title") || (page.title.isEmpty() && name.equalsIgnoreCase("twitter:title"))) page.title = content;
        if (name.equalsIgnoreCase("og:image") || (page.image.isEmpty() && name.equalsIgnoreCase("twitter:image"))) page.image = content;
    }
    if (page.title.isEmpty())
        if (const int at = html.indexOfIgnoreCase("<title"); at >= 0)
            page.title = withoutEntities(html.substring(at, juce::jmin(html.length(), at + 2000)).fromFirstOccurrenceOf(">", false, false).upToFirstOccurrenceOf("<", false, false));
    page.title = clean(page.title, longestTitle, true);
    return page;
}

// Reads at most the given number of bytes from an address; empty if it could not be reached.
using Fetch = std::function<juce::MemoryBlock(const juce::URL&, size_t)>;
inline Card lookUp(const juce::String& url, const Fetch& fetch)
{
    constexpr size_t mostText = 768 * 1024, mostPicture = 6 * 1024 * 1024;
    constexpr int mostPixels = 40 * 1000 * 1000;
    const auto words = [](const juce::MemoryBlock& data) { return juce::String::createStringFromData(data.getData(), (int) data.getSize()); };
    Card card;
    if (const auto video = youtube(url); video.id.isNotEmpty())
    {
        const auto reply = fetch(juce::URL("https://www.youtube.com/oembed").withParameter("format", "json")
                                     .withParameter("url", "https://www.youtube.com/watch?v=" + video.id), mostText);
        card.title = clean(juce::JSON::parse(words(reply)).getProperty("title", {}).toString(), longestTitle, true);
        if (card.title.isNotEmpty())
            card.image = thumbnail(picture(fetch(juce::URL::createWithoutParsing("https://i.ytimg.com/vi/" + video.id + "/mqdefault.jpg"), mostPicture), mostPixels));
        return card;
    }
    const auto data = fetch(juce::URL::createWithoutParsing(url), mostPicture);
    if (pictureSize(data).x > 0) { card.image = thumbnail(picture(data, mostPixels)); return card; }
    auto page = describe(words(juce::MemoryBlock(data.getData(), juce::jmin(mostText, data.getSize()))));
    card.title = page.title;
    const auto scheme = url.upToFirstOccurrenceOf("://", true, false);
    if (page.image.startsWith("//")) page.image = "https:" + page.image;
    else if (page.image.startsWithChar('/')) page.image = scheme + url.substring(scheme.length()).initialSectionNotContaining("/?#") + page.image;
    if (isWebAddress(page.image)) card.image = thumbnail(picture(fetch(juce::URL::createWithoutParsing(page.image), mostPicture), mostPixels));
    return card;
}
}
