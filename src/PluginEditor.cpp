#include "PluginEditor.h"
#include "BinaryData.h"

namespace
{
constexpr juce::int64 maxFileBytes = 64 * 1024 * 1024;
juce::var failure(const juce::String& message)
{
    auto* result = new juce::DynamicObject();
    result->setProperty("error", message);
    return result;
}

std::optional<juce::WebBrowserComponent::Resource> resource(const juce::String& path)
{
    const char* data = nullptr;
    int size = 0;
    juce::String mime;
    if (path == "/" || path == "/index.html") { data = ShareAssets::index_html; size = ShareAssets::index_htmlSize; mime = "text/html"; }
    else if (path == "/app.js") { data = ShareAssets::app_js; size = ShareAssets::app_jsSize; mime = "text/javascript"; }
    else if (path == "/puter-service.js") { data = ShareAssets::puterservice_js; size = ShareAssets::puterservice_jsSize; mime = "text/javascript"; }
    else if (path == "/style.css") { data = ShareAssets::style_css; size = ShareAssets::style_cssSize; mime = "text/css"; }
    else if (path == "/juce/index.js") { data = ShareAssets::index_js; size = ShareAssets::index_jsSize; mime = "text/javascript"; }
    else if (path == "/juce/check_native_interop.js") { data = ShareAssets::check_native_interop_js; size = ShareAssets::check_native_interop_jsSize; mime = "text/javascript"; }
    if (data == nullptr) return std::nullopt;
    std::vector<std::byte> bytes(static_cast<size_t>(size));
    std::memcpy(bytes.data(), data, static_cast<size_t>(size));
    return juce::WebBrowserComponent::Resource {std::move(bytes), mime};
}
}

juce::WebBrowserComponent::Options ShareEditor::browserOptions()
{
    using Browser = juce::WebBrowserComponent;
    return Browser::Options()
        .withBackend(Browser::Options::Backend::defaultBackend)
#if JUCE_WINDOWS
        .withBackend(Browser::Options::Backend::webview2)
#endif
        .withNativeIntegrationEnabled()
        .withKeepPageLoadedWhenBrowserIsHidden()
        .withResourceProvider(resource)
        .withNativeFunction("signIn", [this](const juce::Array<juce::var>& args, Browser::NativeFunctionCompletion complete)
        {
            if (args.size() == 1 && args[0].toString() == "embedded") beginAuth(std::move(complete));
            else beginBrowserAuth(std::move(complete));
        })
        .withNativeFunction("cancelSignIn", [this](const juce::Array<juce::var>&, Browser::NativeFunctionCompletion complete)
        {
            returnToFiles("Sign-in cancelled. You can try again.");
            complete(true);
        })
        .withNativeFunction("stageFile", [this](const juce::Array<juce::var>& args, Browser::NativeFunctionCompletion complete)
        {
            if (args.size() != 2 || !args[0].isString() || !args[1].isString())
            {
                complete(failure("Expected a file name and base64 bytes"));
                return;
            }
            auto name = args[0].toString();
            auto encoded = args[1].toString();
            if (name.isEmpty() || name == "." || name == ".." || name.containsAnyOf("/\\:")
                || name.length() > 180 || encoded.length() > ((maxFileBytes + 2) / 3) * 4)
            {
                complete(failure("Invalid file name or file exceeds 64 MiB"));
                return;
            }
            auto directory = cache.getChildFile(juce::Uuid().toString());
            auto safe = juce::Component::SafePointer<ShareEditor>(this);
            workers.addJob([directory, name, encoded, safe, complete]()
            {
                juce::MemoryOutputStream decoded;
                if (!juce::Base64::convertFromBase64(decoded, encoded)
                    || decoded.getDataSize() > static_cast<size_t>(maxFileBytes))
                {
                    complete(failure("Invalid or oversized file data"));
                    return;
                }
                auto file = directory.getChildFile(name);
                if (directory.createDirectory().failed() || !file.replaceWithData(decoded.getData(), decoded.getDataSize()))
                {
                    complete(failure("Could not write local cache"));
                    return;
                }
                juce::MessageManager::callAsync([safe, file, complete]()
                {
                    if (safe == nullptr) { complete(failure("Editor closed")); return; }
                    safe->drag.staged = file;
                    safe->drag.setButtonText("Drag into DAW: " + file.getFileName());
                    safe->drag.setEnabled(true);
                    complete(file.getFileName());
                });
            });
        });
}

ShareEditor::ShareEditor(ShareProcessor& owner)
    : AudioProcessorEditor(owner),
      cache(juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
          .getChildFile("PuterDawShare/Cache").getChildFile(juce::Uuid().toString())),
      browser(browserOptions())
{
    addAndMakeVisible(choose);
    addAndMakeVisible(drag);
    addAndMakeVisible(browser);
    addAndMakeVisible(openPuter);
    for (auto* control : {&back, &forward, &reload, &closePuter, &browserSignIn}) addChildComponent(control);
    addChildComponent(remoteStatus);
    remoteStatus.setColour(juce::Label::textColourId, juce::Colour(0xffabc8ff));
    openPuter.onClick = [this]() { showPuter("https://puter.com/"); };
    back.onClick = [this]() { if (puterBrowser) puterBrowser->goBack(); };
    forward.onClick = [this]() { if (puterBrowser) puterBrowser->goForward(); };
    reload.onClick = [this]() { if (puterBrowser) puterBrowser->refresh(); };
    closePuter.onClick = [this]() { returnToFiles("Sign-in cancelled. You can try again."); };
    browserSignIn.onClick = [this]() { switchAuthToBrowser(); };
    drag.setEnabled(false);
    choose.onClick = [this]()
    {
        chooser = std::make_unique<juce::FileChooser>("Upload files to Puter", juce::File(), "*", true);
        auto safe = juce::Component::SafePointer<ShareEditor>(this);
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
            | juce::FileBrowserComponent::canSelectMultipleItems, [safe](const juce::FileChooser& selection)
        {
            if (safe == nullptr) return;
            juce::StringArray paths;
            for (const auto& file : selection.getResults()) paths.add(file.getFullPathName());
            safe->importFiles(paths);
        });
    };
    setResizable(true, true);
    setResizeLimits(640, 480, 1400, 1100);
    setSize(880, 680);
    browser.goToURL(juce::WebBrowserComponent::getResourceProviderRoot());
}

ShareEditor::~ShareEditor()
{
    stopTimer();
    loopbackAuth.reset();
    if (authCompletion) authCompletion(failure("Editor closed during sign-in."));
    puterBrowser.reset();
    workers.removeAllJobs(true, -1);
    // Keep staged files: DAWs may reference rather than copy the source after a drop.
}

void ShareEditor::paint(juce::Graphics& g) { g.fillAll(juce::Colour(0xff10141e)); }
void ShareEditor::resized()
{
    auto area = getLocalBounds().reduced(10);
    auto top = area.removeFromTop(34);
    openPuter.setBounds(top.removeFromRight(115));
    top.removeFromRight(8);
    choose.setBounds(top);
    area.removeFromTop(8);
    drag.setBounds(area.removeFromBottom(38));
    area.removeFromBottom(8);
    browser.setBounds(area);
    if (puterBrowser)
    {
        auto nav = area.removeFromTop(34);
        back.setBounds(nav.removeFromLeft(65));
        forward.setBounds(nav.removeFromLeft(75));
        reload.setBounds(nav.removeFromLeft(65));
        browserSignIn.setBounds(nav.removeFromLeft(150));
        closePuter.setBounds(nav.removeFromRight(260));
        area.removeFromTop(6);
        remoteStatus.setBounds(area.removeFromBottom(48));
        puterBrowser->setBounds(area);
    }
}

void ShareEditor::showPuter(const juce::String& url)
{
    if (!puterBrowser)
    {
        puterBrowser = std::make_unique<PuterBrowser>();
        puterBrowser->onNavigation = [this](const juce::String& host)
        {
            remoteStatus.setText("Secure Puter page: " + host, juce::dontSendNotification);
        };
        puterBrowser->onError = [this](const juce::String& message)
        {
            remoteStatus.setText(message, juce::dontSendNotification);
        };
        puterBrowser->onReturn = [this](const AuthNavigation::Return& result)
        {
            // Never destroy a WebView from within its navigation delegate.
            auto safe = juce::Component::SafePointer<ShareEditor>(this);
            juce::MessageManager::callAsync([safe, result]() { if (safe != nullptr) safe->finishAuth(result); });
        };
        puterBrowser->onClose = [this]()
        {
            auto safe = juce::Component::SafePointer<ShareEditor>(this);
            juce::MessageManager::callAsync([safe]() { if (safe != nullptr) safe->returnToFiles("Sign-in cancelled."); });
        };
        puterBrowser->onProviderRequest = [this]()
        {
            const auto callback = activeAuthCallback;
            auto safe = juce::Component::SafePointer<ShareEditor>(this);
            juce::MessageManager::callAsync([safe, callback]()
            {
                if (safe != nullptr && safe->activeAuthCallback == callback) safe->switchAuthToBrowser();
            });
        };
        addAndMakeVisible(*puterBrowser);
    }
    for (auto* control : {&back, &forward, &reload, &closePuter}) control->setVisible(true);
    remoteStatus.setVisible(true);
    browserSignIn.setVisible(static_cast<bool>(authCompletion));
    browser.setVisible(false);
    choose.setEnabled(false);
    openPuter.setEnabled(false);
    drag.setVisible(false);
    resized();
    puterBrowser->goToURL(url);
}

void ShareEditor::beginAuth(juce::WebBrowserComponent::NativeFunctionCompletion complete)
{
    if (authCompletion) { complete(failure("Sign-in is already in progress.")); return; }
    authCompletion = std::move(complete);
    const auto callback = AuthNavigation::callbackFor(juce::Uuid().toString());
    activeAuthCallback = callback;
    // Create the pane before loading; the callback is installed before navigation can complete.
    showPuter("about:blank");
    puterBrowser->expectedCallback = callback;
    startTimer(3 * 60 * 1000);
    puterBrowser->goToURL(AuthNavigation::loginUrl(callback));
}

void ShareEditor::finishAuth(const AuthNavigation::Return& result)
{
    if (!authCompletion || result.callback != activeAuthCallback) return;
    auto complete = std::move(authCompletion);
    authCompletion = {};
    returnToFiles({});
    if (result.error.isNotEmpty() || result.token.isEmpty())
        complete(failure(result.error.isNotEmpty() ? result.error : "Puter did not return a token."));
    else
        complete(result.token); // Delivered only to the bundled, non-navigable sharing UI.
}

void ShareEditor::beginBrowserAuth(juce::WebBrowserComponent::NativeFunctionCompletion complete)
{
    if (authCompletion) { complete(failure("Sign-in is already in progress.")); return; }
    auto safe = juce::Component::SafePointer<ShareEditor>(this);
    loopbackAuth = std::make_unique<LoopbackAuth>([safe](const AuthNavigation::Return& result)
    {
        juce::MessageManager::callAsync([safe, result]() { if (safe != nullptr) safe->finishAuth(result); });
    });
    if (!loopbackAuth->start())
    {
        loopbackAuth.reset();
        complete(failure("Could not start the local sign-in return. Try again or use an API token."));
        return;
    }
    authCompletion = std::move(complete);
    activeAuthCallback = loopbackAuth->getCallbackUrl();
    openPuter.setEnabled(false);
    startTimer(3 * 60 * 1000);
    if (!juce::URL(loopbackAuth->getLoginUrl()).launchInDefaultBrowser())
        returnToFiles("Could not open your browser. Try again or use an API token.");
}

void ShareEditor::switchAuthToBrowser()
{
    if (!authCompletion || loopbackAuth) return;
    auto complete = std::move(authCompletion);
    authCompletion = {};
    returnToFiles({});
    browser.emitEventIfBrowserIsVisible("browserSignInStarted", true);
    beginBrowserAuth(std::move(complete));
}

void ShareEditor::returnToFiles(const juce::String& reason)
{
    stopTimer();
    activeAuthCallback.clear();
    loopbackAuth.reset();
    // Resolve cancellation even when the user closes the remote pane before redirecting.
    auto complete = std::move(authCompletion);
    authCompletion = {};
    puterBrowser.reset(); // Clears its navigation history, including any intercepted callback URL.
    for (auto* control : {&back, &forward, &reload, &closePuter, &browserSignIn}) control->setVisible(false);
    remoteStatus.setVisible(false);
    browser.setVisible(true);
    choose.setEnabled(true);
    openPuter.setEnabled(true);
    drag.setVisible(true);
    resized();
    if (complete) complete(failure(reason.isNotEmpty() ? reason : "Sign-in cancelled."));
}

void ShareEditor::timerCallback()
{
    returnToFiles("Puter sign-in timed out. Please try again.");
}

void ShareEditor::filesDropped(const juce::StringArray& paths, int, int) { importFiles(paths); }

void ShareEditor::importFiles(const juce::StringArray& paths)
{
    // Each file is read on the worker; emit only while the editor is still alive.
    auto safe = juce::Component::SafePointer<ShareEditor>(this);
    for (const auto& path : paths)
        workers.addJob([safe, path]()
        {
            auto file = juce::File(path);
            juce::MemoryBlock bytes;
            auto* object = new juce::DynamicObject();
            juce::var payload(object);
            if (!file.existsAsFile() || file.getSize() > maxFileBytes || !file.loadFileAsData(bytes)
                || bytes.getSize() > static_cast<size_t>(maxFileBytes))
                object->setProperty("error", "Cannot import " + file.getFileName() + " (files only, max 64 MiB)");
            else
            {
                object->setProperty("name", file.getFileName());
                object->setProperty("base64", juce::Base64::toBase64(bytes.getData(), bytes.getSize()));
            }
            juce::MessageManager::callAsync([safe, payload]()
            {
                if (safe != nullptr) safe->browser.emitEventIfBrowserIsVisible("nativeFiles", payload);
            });
        });
}
