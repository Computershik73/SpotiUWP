// SpotifyUWP: chrome script of the built-in sign-in view (Gecko autoconfig).
//
// Loaded by Gecko at startup (general.config.filename, see 00-spotify.js).
// Autoconfig skips the first line of this file, hence the comment above.
//
// It does three things, and nothing else:
//   1. Catches the end of the OAuth flow. accounts.spotify.com redirects to
//      http://127.0.0.1:8898/login?code=...&state=... ; that request is
//      cancelled before it leaves, and its URL goes to the shell over the
//      engine's chrome-to-shell bridge (the "gecko-w10m-bridge" topic, see
//      widget/headless/HeadlessCompositorWidget.cpp in gecko-w10m).
//   2. Hides the browser's own interface: this is a sign-in page, not a
//      browser, and the shell draws its own bar with a close button.
//   3. Keeps a single tab: each sign-in (and each return to about:blank) is
//      opened as a new tab by gecko_w10m_open_url, and the old ones would
//      otherwise sit in memory.

const { classes: Cc, interfaces: Ci, utils: Cu, results: Cr } = Components;
const Services = globalThis.Services;

const REDIRECT = "http://127.0.0.1:8898/login";

function toShell(msg) {
    try {
        msg.id = 0;
        Services.obs.notifyObservers(null, "gecko-w10m-bridge", JSON.stringify(msg));
    } catch (e) {
        Cu.reportError(e);
    }
}

// 1. The redirect.
function catchRedirect(subject) {
    let channel;
    try {
        channel = subject.QueryInterface(Ci.nsIHttpChannel);
    } catch (e) {
        return;
    }
    const url = channel.URI.spec;
    if (!url.startsWith(REDIRECT)) {
        return;
    }
    channel.cancel(Cr.NS_BINDING_ABORTED);
    toShell({ op: "oauth.redirect", url });
}
Services.obs.addObserver({ observe: catchRedirect }, "http-on-modify-request");

// 2. No browser chrome. A user sheet applies to the browser window's own
// document, so everything but the page itself collapses.
try {
    const css =
        '@-moz-document url("chrome://browser/content/browser.xhtml") {' +
        "  #navigator-toolbox, #TabsToolbar, #nav-bar, #PersonalToolbar," +
        "  #titlebar, #toolbar-menubar, #sidebar-box, #sidebar-splitter," +
        "  #sidebar-main, #statuspanel, #fullscr-toggler, #customization-container," +
        "  .browserSidebarContainer > .dialogStack," +
        "  #tab-notification-deck, #global-notificationbox, .notificationbox-stack" +
        "  { visibility: collapse !important; }" +
        "  #browser, #appcontent, #tabbrowser-tabbox { margin: 0 !important; }" +
        "}";
    const sss = Cc["@mozilla.org/content/style-sheet-service;1"]
        .getService(Ci.nsIStyleSheetService);
    const uri = Services.io.newURI("data:text/css;charset=utf-8," + encodeURIComponent(css));
    if (!sss.sheetRegistered(uri, sss.USER_SHEET)) {
        sss.loadAndRegisterSheet(uri, sss.USER_SHEET);
    }
} catch (e) {
    Cu.reportError(e);
}

// 3. One tab.
Services.obs.addObserver({
    observe(win) {
        try {
            const gBrowser = win.gBrowser;
            if (!gBrowser) {
                return;
            }
            gBrowser.tabContainer.addEventListener("TabOpen", event => {
                const tab = event.target;
                // Once the new tab is in place, the others can go.
                win.setTimeout(() => {
                    try {
                        gBrowser.selectedTab = tab;
                        gBrowser.removeAllTabsBut(tab, { animate: false, skipWarnAboutClosingTabs: true });
                    } catch (e) {
                        Cu.reportError(e);
                    }
                }, 0);
            });
            toShell({ op: "ready" });
        } catch (e) {
            Cu.reportError(e);
        }
    }
}, "browser-delayed-startup-finished");

// The shell's word, once the sign-in is done: shut the engine down, and with
// it all the memory it holds (the shell stays; see SignInView.cpp). The quit
// is an ordinary one -- fast shutdown, which would end the whole app with
// _exit, is off in 00-spotify.js.
Services.obs.addObserver({
    observe(subject, topic, data) {
        let message = null;
        try {
            message = JSON.parse(data);
        } catch (e) {
            return;
        }
        if (message && message.op === "quit") {
            Services.startup.quit(Ci.nsIAppStartup.eForceQuit);
        }
    },
}, "gecko-w10m-bridge-reply");
