#pragma once
#include "Rendezvous.h"
#include <juce_audio_formats/juce_audio_formats.h>

#include <vector>

// Saves the audio that a link leads to as a WAV file. The work of finding it is done by yt-dlp, a separate free program
// that is not part of this one: a copy already on the computer is used, or its makers' own copy is fetched when the
// person here agrees to it. One link is worked on at a time, on a thread that exists only while there is something to do.
class LinkAudio
{
public:
    enum class Stage { none, waiting, looking, needsTool, fetchingTool, saving, converting, saved, failed };
    struct Job
    {
        juce::String url, title;
        Stage stage = Stage::none;
        float part = -1.0f;      // done so far, below 0 while unknown
        juce::int64 size = 0;    // of the program, when it is needed
        juce::String problem;
        juce::File file;
        bool busy() const { return stage != Stage::none && stage != Stage::needsTool && stage != Stage::saved && stage != Stage::failed; }
    };

    LinkAudio();
    ~LinkAudio();

    // Whether audio is what people usually want from this site, so that saving it is worth a button.
    static bool suits(const juce::String& url);

    void save(const juce::String& url, const juce::String& title);
    void getTool(const juce::String& url);  // the person agreed to fetch yt-dlp; the link is saved after that
    void cancel(const juce::String& url);
    Job look(const juce::String& url) const;
    int version() const { return changes; } // changes with every change of a stage

    std::function<void(const juce::File&)> onSaved; // called on the working thread
    juce::File folder;                              // where finished files go
    juce::File tool;                                // for tests: used in place of any other copy
    std::function<void(Job&)> staged;               // for tests: what is told in place of what is happening

    // A file as downloaded becomes a 24-bit WAV; empty if this computer has no decoder for it.
    static juce::File toWav(const juce::File& from, const juce::File& to, const std::atomic<bool>& stop, juce::String& problem);

private:
    struct Release { juce::String url, digest; juce::int64 size = 0; };
    void work();
    void run(Job, bool mayFetch);
    void change(const juce::String& url, const std::function<void(Job&)>&, bool stageChanged = true);
    void startWork();
    // Asks for a page or file so that cancelling reaches it, and says whether it was there.
    bool connect(juce::WebInputStream&, const std::function<void()>& connected);
    bool stopped() const { return quitting || cancelled; }
    juce::File findTool() const;
    Release latest(juce::String& problem);
    juce::File fetchTool(const juce::String& url, const Release&, juce::String& problem);

    mutable std::mutex lock;
    std::vector<Job> jobs;                     // guarded by lock
    juce::StringArray agreed;                  // links whose saving may fetch the program; guarded by lock
    juce::String current;                      // guarded by lock
    bool working = false;                      // guarded by lock
    juce::WebInputStream* active = nullptr;    // guarded by lock
    Release release;                           // working thread
    std::atomic<int> changes {0};
    std::atomic<bool> cancelled {false}, quitting {false};
    std::thread worker;
};
