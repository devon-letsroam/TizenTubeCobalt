package org.chromium.content_public.browser;

import org.chromium.services.media_session.MediaMetadata;

// Compile-only Chromium API. The pinned APK supplies the actual observer.
public abstract class MediaSessionObserver {
    private MediaSession session;
    protected MediaSessionObserver(MediaSession session) { this.session = session; }
    public final MediaSession getMediaSession() { return session; }
    public final void stopObserving() { session = null; }
    public void mediaSessionDestroyed() {}
    public void mediaSessionMetadataChanged(MediaMetadata metadata) {}
}
