// Compile-time signature only. The verified Cobalt class owns the implementation.
package dev.cobalt.media;

public abstract class VideoSurfaceView extends android.view.SurfaceView {
    public VideoSurfaceView(android.content.Context context) { super(context); }
    public abstract void shieldSetZOrder(boolean front);
}
