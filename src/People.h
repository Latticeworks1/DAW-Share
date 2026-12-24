#pragma once
#include "Pairing.h"

#include <openssl/sha.h>

#include <algorithm>
#include <mutex>
#include <vector>

// The people this computer has connected with. While connected, both sides exchange a lasting random identifier, a fresh
// random number and a name; the two numbers make a secret that only they know. A box on the code server is named by a
// hash of that secret and of whom it is for, so either can later leave a request there with no code and no account, and
// the server learns neither name nor identity.
class People
{
public:
    struct Person { juce::String id, name, secret; juce::int64 last = 0; };
    static constexpr int most = 50, longestName = 40;

    static juce::String randomHex()
    {
        unsigned char bytes[16];
        return RAND_bytes(bytes, sizeof bytes) == 1 ? juce::String::toHexString(bytes, sizeof bytes, 0) : juce::String();
    }

    static bool isHex(const juce::String& text) { return text.length() == 32 && text.containsOnly("0123456789abcdef"); }

    static juce::String cleanName(const juce::String& name)
    {
        juce::String clean;
        for (auto c : name) if (c >= 32 && c != 127) clean << juce::String::charToString(c);
        return clean.trim().substring(0, longestName);
    }

    // The same for both sides, whichever number is whose.
    static juce::String secretFrom(const juce::String& a, const juce::String& b) { return hash(a < b ? a + b : b + a); }
    static juce::String box(const Person& with, const juce::String& recipient) { return hash(with.secret + recipient); }

    void use(const juce::File& where) // the same file again does nothing
    {
        std::lock_guard<std::mutex> guard(lock);
        if (file == where) return;
        file = where;
        read();
        if (!isHex(id)) { id = randomHex(); write(); }
    }

    juce::String myId() const { std::lock_guard<std::mutex> guard(lock); return id; }
    juce::String myName() const { std::lock_guard<std::mutex> guard(lock); return name; }
    std::vector<Person> list() const { std::lock_guard<std::mutex> guard(lock); return people; }

    void setMyName(const juce::String& chosen)
    {
        std::lock_guard<std::mutex> guard(lock);
        if (cleanName(chosen) == name) return;
        read(); // another instance may have written since
        name = cleanName(chosen);
        write();
    }

    void add(Person person)
    {
        std::lock_guard<std::mutex> guard(lock);
        if (!isHex(person.id) || person.id == id) return;
        read();
        for (const auto& known : people) if (known.id == person.id && person.name.isEmpty()) person.name = known.name;
        people.erase(std::remove_if(people.begin(), people.end(), [&](const Person& p) { return p.id == person.id; }), people.end());
        people.insert(people.begin(), person); // most recent first
        if (people.size() > (size_t) most) people.resize((size_t) most);
        write();
    }

    // Another instance of the plugin may have connected with someone.
    void refresh() { std::lock_guard<std::mutex> guard(lock); if (file != juce::File()) read(); }

private:
    static juce::String hash(const juce::String& text)
    {
        unsigned char digest[SHA256_DIGEST_LENGTH];
        SHA256(reinterpret_cast<const unsigned char*>(text.toRawUTF8()), text.getNumBytesAsUTF8(), digest);
        return juce::String::toHexString(digest, sizeof digest, 0);
    }

    void read()
    {
        if (!file.existsAsFile()) return;
        const auto json = juce::JSON::parse(file.loadFileAsString());
        if (!isHex(json["id"].toString())) return;
        id = json["id"].toString();
        name = cleanName(json["name"].toString());
        people.clear();
        if (const auto* all = json["people"].getArray())
            for (const auto& p : *all)
                people.push_back({p["id"].toString(), cleanName(p["name"].toString()), p["secret"].toString(), (juce::int64) p["last"]});
    }

    void write()
    {
        auto* object = new juce::DynamicObject();
        object->setProperty("id", id);
        object->setProperty("name", name);
        juce::Array<juce::var> all;
        for (const auto& p : people)
        {
            auto* entry = new juce::DynamicObject();
            entry->setProperty("id", p.id); entry->setProperty("name", p.name);
            entry->setProperty("secret", p.secret); entry->setProperty("last", p.last);
            all.add(juce::var(entry));
        }
        object->setProperty("people", all);
        file.getParentDirectory().createDirectory();
        if (!file.replaceWithText(juce::JSON::toString(juce::var(object)))) return;
        std::error_code ignored; // the file holds the secrets
        std::filesystem::permissions(std::filesystem::u8path(file.getFullPathName().toStdString()),
            std::filesystem::perms::owner_read | std::filesystem::perms::owner_write, ignored);
    }

    mutable std::mutex lock;
    juce::File file;
    juce::String id, name;
    std::vector<Person> people;
};
