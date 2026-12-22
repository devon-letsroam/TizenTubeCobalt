
.method protected onResume()V
    .locals 1
    invoke-super {p0}, Ldev/cobalt/coat/CobaltActivity;->onResume()V
    iget-object v0, p0, Ldev/cobalt/app/MainActivity;->hdr:Ldev/cobalt/coat/ShieldHdr;
    if-nez v0, :ready
    new-instance v0, Ldev/cobalt/coat/ShieldHdr;
    invoke-direct {v0, p0}, Ldev/cobalt/coat/ShieldHdr;-><init>(Ldev/cobalt/coat/CobaltActivity;)V
    iput-object v0, p0, Ldev/cobalt/app/MainActivity;->hdr:Ldev/cobalt/coat/ShieldHdr;
    :ready
    invoke-virtual {v0}, Ldev/cobalt/coat/ShieldHdr;->resume()V
    return-void
.end method

.method protected onPause()V
    .locals 1
    iget-object v0, p0, Ldev/cobalt/app/MainActivity;->hdr:Ldev/cobalt/coat/ShieldHdr;
    if-eqz v0, :done
    invoke-virtual {v0}, Ldev/cobalt/coat/ShieldHdr;->pause()V
    :done
    invoke-super {p0}, Ldev/cobalt/coat/CobaltActivity;->onPause()V
    return-void
.end method

.method public dispatchKeyEvent(Landroid/view/KeyEvent;)Z
    .locals 1
    iget-object v0, p0, Ldev/cobalt/app/MainActivity;->hdr:Ldev/cobalt/coat/ShieldHdr;
    if-eqz v0, :normal
    invoke-virtual {v0, p1}, Ldev/cobalt/coat/ShieldHdr;->key(Landroid/view/KeyEvent;)Z
    move-result v0
    if-nez v0, :end
    :normal
    invoke-super {p0, p1}, Ldev/cobalt/coat/CobaltActivity;->dispatchKeyEvent(Landroid/view/KeyEvent;)Z
    move-result v0
    :end
    return v0
.end method
