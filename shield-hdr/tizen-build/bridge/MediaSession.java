package org.chromium.content_public.browser;

// Compile-only Chromium API. The test session never controls playback.
public abstract class MediaSession {
    public static MediaSession fromWebContents(WebContents page) {
        return page == null ? null : new MediaSession() {};
    }
}
