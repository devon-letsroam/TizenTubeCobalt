package org.chromium.content_public.browser;

// Compile-only declarations for the pinned Cobalt APK. No Chromium classes ship in classes4.dex.
public abstract class WebContentsObserver {
    public WebContentsObserver(WebContents page) {}
    public final void observe(WebContents page) {}
    public void navigationEntryCommitted(LoadCommittedDetails details) {}
    public void mediaStartedPlaying() {}
    public void mediaStoppedPlaying() {}
    public void webContentsDestroyed() {}
}
