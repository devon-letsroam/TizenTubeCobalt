package org.chromium.services.media_session;

// Compile-only Chromium API for synthetic test metadata.
public final class MediaMetadata {
    private final String title;
    public MediaMetadata(String title, String artist, String album) { this.title = title; }
    public String getTitle() { return title; }
}
