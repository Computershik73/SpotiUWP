// SpotifyUWP: default preferences of the built-in sign-in view.
//
// Staged into browser/defaults/preferences/. The leading "00-" matters:
// Gecko applies this directory in reverse alphabetical order, so the first
// name is applied last and wins over firefox.js (see gecko-w10m's
// tools/build-appx.sh, where this was found out).
//
// The graphics and memory values are gecko-w10m's, measured on the
// phones; the rest turn a browser into a sign-in page.

// --- what this engine is for ----------------------------------------------
pref("general.config.filename", "spotify-signin.js");
pref("general.config.obscure_value", 0);
pref("general.config.sandbox_enabled", false);

pref("browser.startup.homepage", "about:blank");
pref("browser.startup.page", 0);
pref("browser.startup.firstrunSkipsHomepage", false);
pref("browser.tabs.closeWindowWithLastTab", false);
pref("browser.sessionstore.resume_from_crash", false);
// No automatic Safe Mode after interrupted sign-ins (see gecko_bootstrap.cpp).
pref("toolkit.startup.max_resumed_crashes", -1);
pref("browser.sessionstore.max_tabs_undo", 0);
pref("browser.aboutwelcome.enabled", false);
pref("browser.startup.upgradeDialog.enabled", false);
pref("datareporting.policy.firstRunURL", "");
pref("startup.homepage_welcome_url", "");
pref("startup.homepage_welcome_url.additional", "");
pref("startup.homepage_override_url", "");

// No password manager, no form history: the password typed here goes to
// accounts.spotify.com and nowhere else, not even into this profile.
pref("signon.rememberSignons", false);
pref("signon.autofillForms", false);
pref("browser.formfill.enable", false);
pref("signon.management.page.breach-alerts.enabled", false);
pref("browser.urlbar.trustPanel.featureGate", false);

// A phone: touch, mobile viewport, pinch zoom.
pref("dom.w3c_touch_events.enabled", 1);
pref("dom.meta-viewport.enabled", true);
pref("apz.allow_zooming", true);
pref("apz.allow_double_tap_zooming", true);
pref("ui.touch.radius.enabled", true);
pref("browser.uidensity", 2);

// --- graphics (gecko-w10m) -----------------------------------------------
pref("gfx.webrender.software", false);
pref("gfx.webrender.software.d3d11", true);
pref("gfx.webrender.software.d3d11.gpu-shading", true);
pref("gfx.webrender.max-partial-present-rects", 0);
pref("gfx.webrender.allow-partial-present-buffer-age", false);
pref("gfx.webrender.texture-cache.small", true);
pref("gfx.canvas.accelerated", true);
pref("gfx.canvas.accelerated.allow-in-parent", true);
pref("gfx.canvas.accelerated.force-enabled", true);
pref("dom.gamepad.enabled", false);
pref("dom.gamepad.extensions.enabled", false);
pref("dom.gamepad.haptic_feedback.enabled", false);
pref("privacy.fingerprintingProtection.overrides",
     "-ScreenRect,-ScreenAvailRect,-WindowOuterSize");

// --- memory: this engine shares the app with the player -------------------
pref("image.mem.surfacecache.max_size_kb", 32768);
pref("browser.sessionhistory.max_total_viewers", 0);
pref("browser.cache.memory.capacity", 8192);
pref("javascript.options.mem.nursery.max_kb", 8192);
pref("browser.tabs.unloadOnLowMemory", true);
pref("dom.max_script_run_time", 20);
pref("layout.css.report_errors", false);
pref("media.autoplay.default", 5);

// --- nothing in the background ----------------------------------------------
pref("network.http.http3.enable", false);
pref("browser.ml.enable", false);
pref("browser.ml.chat.enabled", false);
pref("browser.ml.linkPreview.enabled", false);
pref("security.remote_settings.intermediates.enabled", false);
pref("security.remote_settings.crlite_filters.enabled", false);
pref("security.pki.crlite_mode", 0);
pref("browser.safebrowsing.malware.enabled", false);
pref("browser.safebrowsing.phishing.enabled", false);
pref("browser.safebrowsing.downloads.enabled", false);
pref("browser.safebrowsing.provider.google4.updateURL", "");
pref("browser.safebrowsing.provider.google4.gethashURL", "");
pref("browser.safebrowsing.provider.mozilla.updateURL", "");
pref("browser.safebrowsing.provider.mozilla.gethashURL", "");
pref("urlclassifier.trackingTable", "");
pref("app.normandy.enabled", false);
pref("app.normandy.api_url", "");
pref("app.shield.optoutstudies.enabled", false);
pref("datareporting.healthreport.uploadEnabled", false);
pref("datareporting.policy.dataSubmissionEnabled", false);
pref("toolkit.telemetry.unified", false);
pref("toolkit.telemetry.archive.enabled", false);
pref("extensions.update.enabled", false);
pref("app.update.enabled", false);
pref("browser.search.update", false);
pref("sidebar.revamp", false);
pref("sidebar.verticalTabs", false);

// --- after gecko-w10m's device crashes ---------------------------------
// The media sanity test decodes a video in a hidden window on a fresh
// profile's first start -- through mfplat/DXVA, after which gecko-w10m's
// compositor died about 2.5 s later. This profile is always fresh at first.
pref("media.sanity-test.disabled", true);
// A second DXVA session overflowed the Adreno driver's stack (0xc00000fd).
pref("media.wmf.dxva.max-videos", 1);
pref("gfx.direct3d11.reuse-decoder-device", true);
pref("gfx.direct3d11.reuse-decoder-device.force-enabled", true);
pref("media.memory_cache_max_size", 4096);
pref("media.memory_caches_combined_limit_kb", 24576);
pref("media.mediasource.eviction_threshold.video", 12582912);
pref("media.mediasource.eviction_threshold.audio", 3145728);

// --- gecko-w10m's low-memory defaults, always: a sign-in page shares ------------
// the app's 390 MB (on a 1 GB phone) with the player.
pref("javascript.options.mem.gc_parallel_marking", false);
pref("javascript.options.mem.gc_high_frequency_small_heap_growth", 150);
pref("javascript.options.mem.gc_high_frequency_large_heap_growth", 120);
pref("javascript.options.mem.gc_low_frequency_heap_growth", 120);
pref("javascript.options.mem.gc_small_heap_size_max_mb", 50);
pref("javascript.options.mem.gc_large_heap_size_min_mb", 200);
pref("javascript.options.mem.gc_allocation_threshold_mb", 16);
pref("javascript.options.mem.gc_malloc_threshold_base_mb", 20);
pref("javascript.options.mem.gc_max_helper_threads", 2);
pref("browser.sessionhistory.max_entries", 25);
pref("network.buffer.cache.size", 16384);
pref("network.http.http2.default-hpack-buffer", 4096);
pref("network.http.speculative-parallel-limit", 0);
pref("network.dns.disablePrefetch", true);
pref("network.prefetch-next", false);
pref("browser.places.speculativeConnect.enabled", false);
pref("browser.urlbar.speculativeConnect.enabled", false);
pref("gfx.webrender.enable-subpixel-aa", false);
pref("gfx.webrender.enable-low-priority-pool", false);
pref("image.mem.surfacecache.min_expiration_ms", 20000);
pref("gfx.font_rendering.wordcache.maxentries", 3000);
pref("browser.backup.enabled", false);
pref("browser.profiles.enabled", false);
pref("browser.taskbarTabs.enabled", false);
pref("browser.translations.enable", false);
pref("identity.fxaccounts.enabled", false);
pref("browser.newtabpage.enabled", false);
pref("browser.newtab.preload", false);
pref("nimbus.rollouts.enabled", false);
pref("browser.places.interactions.enabled", false);
pref("reader.parse-on-load.enabled", false);

// --- shutting down inside someone else's process --------------------------
// After sign-in the engine is shut down to give its memory back (SignInView).
// Gecko's release default ends a shutdown with _exit, which here would take
// the whole app along; the late-write checks and the shutdown watchdog
// (which crashes the process when a phase hangs) are firefox.exe's business.
pref("toolkit.shutdown.fastShutdownStage", 0);
pref("toolkit.shutdown.lateWriteChecksStage", 0);
pref("toolkit.asyncshutdown.crash_timeout", 3600000);
pref("browser.sessionstore.resume_session_once", false);
