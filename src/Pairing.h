#pragma once
#include "Transfer.h"
#include <juce_core/juce_core.h>

#include <openssl/evp.h>
#include <openssl/pem.h>
#include <openssl/rand.h>
#include <openssl/x509.h>

#include <filesystem>

// What each side keeps so that the two can reconnect without exchanging codes again: its own certificate, connection
// credentials and UDP port, and the description received from the other side. The certificate fingerprint in that
// description is verified on every connection, so only the machine that was paired can come back.
struct Pairing
{
    bool hosting = false;
    Transfer::Identity me;
    juce::String myCode, theirCode;

    bool usable() const { return me.port != 0 && !me.keyPem.empty() && theirCode.isNotEmpty(); }

    static Transfer::Identity newIdentity()
    {
        Transfer::Identity identity;
        EVP_PKEY* key = EVP_EC_gen("P-256");
        X509* certificate = X509_new();
        unsigned char random[34] {};
        if (key != nullptr && certificate != nullptr && RAND_bytes(random, sizeof random) == 1)
        {
            ASN1_INTEGER_set(X509_get_serialNumber(certificate), 1 + (((long) random[0] << 8) | random[1]));
            X509_gmtime_adj(X509_getm_notBefore(certificate), -86400);
            X509_gmtime_adj(X509_getm_notAfter(certificate), 86400L * 3650);
            X509_set_pubkey(certificate, key);
            auto* name = X509_get_subject_name(certificate);
            X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_ASC, reinterpret_cast<const unsigned char*>("DAW Share"), -1, -1, 0);
            X509_set_issuer_name(certificate, name);
            if (X509_sign(certificate, key, EVP_sha256()) > 0)
            {
                identity.certificatePem = pem([&](BIO* bio) { return PEM_write_bio_X509(bio, certificate); });
                identity.keyPem = pem([&](BIO* bio) { return PEM_write_bio_PrivateKey(bio, key, nullptr, nullptr, 0, nullptr, nullptr); });
                static const char* const alphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
                for (int i = 2; i < 10; ++i) identity.ufrag += alphabet[random[i] % 62];
                for (int i = 10; i < 34; ++i) identity.password += alphabet[random[i] % 62];
                identity.port = (uint16_t) (40000 + juce::Random::getSystemRandom().nextInt(20000));
            }
        }
        X509_free(certificate);
        EVP_PKEY_free(key);
        return identity;
    }

    static juce::File defaultFile()
    {
        auto folder = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory);
       #if JUCE_MAC
        folder = folder.getChildFile("Application Support");
       #endif
        return folder.getChildFile("DAW Share").getChildFile("pairing.json");
    }

    void save(const juce::File& file) const
    {
        auto* object = new juce::DynamicObject();
        object->setProperty("hosting", hosting);
        object->setProperty("certificate", juce::String(me.certificatePem));
        object->setProperty("key", juce::String(me.keyPem));
        object->setProperty("ufrag", juce::String(me.ufrag));
        object->setProperty("password", juce::String(me.password));
        object->setProperty("port", (int) me.port);
        object->setProperty("mine", myCode);
        object->setProperty("theirs", theirCode);
        file.getParentDirectory().createDirectory();
        if (!file.replaceWithText(juce::JSON::toString(juce::var(object)))) return;
        std::error_code ignored; // the file holds a private key
        std::filesystem::permissions(std::filesystem::u8path(file.getFullPathName().toStdString()),
            std::filesystem::perms::owner_read | std::filesystem::perms::owner_write, ignored);
    }

    static Pairing load(const juce::File& file)
    {
        Pairing pairing;
        if (!file.existsAsFile()) return pairing;
        const auto json = juce::JSON::parse(file.loadFileAsString());
        pairing.hosting = (bool) json["hosting"];
        pairing.me.certificatePem = json["certificate"].toString().toStdString();
        pairing.me.keyPem = json["key"].toString().toStdString();
        pairing.me.ufrag = json["ufrag"].toString().toStdString();
        pairing.me.password = json["password"].toString().toStdString();
        const int port = (int) json["port"];
        pairing.me.port = port > 0 && port < 65536 ? (uint16_t) port : 0;
        pairing.myCode = json["mine"].toString();
        pairing.theirCode = json["theirs"].toString();
        return pairing;
    }

private:
    template <typename Writer>
    static std::string pem(Writer write)
    {
        BIO* bio = BIO_new(BIO_s_mem());
        std::string text;
        if (bio != nullptr && write(bio) == 1)
        {
            char* data = nullptr;
            const long size = BIO_get_mem_data(bio, &data);
            if (size > 0) text.assign(data, (size_t) size);
        }
        BIO_free(bio);
        return text;
    }
};
