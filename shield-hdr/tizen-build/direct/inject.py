#!/usr/bin/env python3
"""Guarded direct VP9 adapter for the verified, staged TizenTube 2.0.3 ARM release."""
import hashlib
from pathlib import Path
import re
import sys
import xml.etree.ElementTree as ET

B = 'Ldev/cobalt/media/MediaCodecBridge;'
D = 'Ldev/cobalt/media/ShieldDirect;'
RESULT = 'Ldev/cobalt/media/MediaCodecBridge$CreateMediaCodecBridgeResult;'
EXPECTED = {
    'MediaCodecBridge': 'fe0c8c5a365ccabea38a79d496772d863d9f1123f6f0d8480858e78a085ccdb5',
    'MediaCodecBridge$ColorInfo': '5855788422568cddd919a0a622d02bd1c060c8dde76af1c4599f47673d2c0643',
    'MediaCodecBridge$1': '8a4c64539cfc9a4c2fa6890ec8abd22072fe660c441e0119f48af7810b6ee895',
    'MediaCodecBridge$2': '06185c0a0452d24327144b2e20c87062f9509145a237684376916d79a0ae5218',
    'MediaCodecBridge$CreateMediaCodecBridgeResult': '5f53b291bae4a3b5e1eeda044c74dca4c08cef823067210e43234e83399e573a',
    'MediaCodecBridge$Natives': '357094f555c27e2b1415d878bf2fef743378af607b32438e1875fdfd0a5bad44',
    'MediaCodecBridgeJni': 'd19b95b6b93f29d8fcfc90e622191258178be118572027be48a3b0f88ee8cbf8',
    'MediaCodecOutputTracker': '3cb6c7f65f81d45ccf0d3ecdc0352dcc540ab7b4e83f7816d1b39997dfceb106',
    '../util/SynchronizedHolder': 'fe5b17a709408e8869fc5d5bda73a796f19cab93f6b95afb89aed082a93d8d96',
    '../../../org/chromium/base/ContextUtils': '5676f172b27ee8e39c0b7455b4aa387b050c377b477697295221dbbe2bc864d5',
}
A = '{http://schemas.android.com/apk/res/android}'


def check(ok, message):
    if not ok:
        raise SystemExit('Direct adapter stopped for review: ' + message)


def once(text, marker, insert):
    check(text.count(marker) == 1, 'expected unique bridge marker ' + marker)
    return text.replace(marker, insert)


def rewrite(text, signature, edit):
    matches = list(re.finditer(r'^\.method [^\n]+ ' + re.escape(signature) + r'\n[\s\S]*?^\.end method', text, re.M))
    check(len(matches) == 1, 'missing or ambiguous method ' + signature)
    m = matches[0]
    return text[:m.start()] + edit(m[0]) + text[m.end():]


def before(text, marker, code):
    return once(text, marker, code + '\n' + marker)


def guard(code, register='p0'):
    return f'''    iget-object v0, {register}, {B}->mShieldDirect:{D}
    if-eqz v0, :shield_stock
{code}
    :shield_stock'''


def patch_bridge(s):
    # Package-private access for the four fields needed by the adapter.
    for name, mod in [('mCallback','final '), ('mFrameRendererListener','final '),
                      ('mNativeBridgeLock','final '), ('mNativeMediaCodecBridge','')]:
        s = once(s, f'.field private {mod}{name}:', f'.field {mod}{name}:')
    s = before(s, '.field final mCallback:', f'.field mShieldDirect:{D}')
    # Only the explicit direct entry may use an empty framework decoder holder.
    s = once(s, '    if-eqz p3, :cond_6', f'''    if-nez p3, :shield_ctor
    invoke-static {{p4}}, {D}->named(Ljava/lang/String;)Z
    move-result v2
    if-eqz v2, :cond_6
    :shield_ctor''')
    s = before(s, '    .line 358\n', '    if-eqz p3, :goto_1')
    s = before(s, '    .line 379\n', '    if-eqz p3, :goto_2')
    # Only publish the adapter after it starts. Null means run the entire stock factory.
    signature, = re.findall(r'^\.method public static createVideoMediaCodecBridge(\(.*\))V$', s, re.M)
    check(signature.endswith(RESULT+')'), 'factory result')
    inputs = signature[:-len(RESULT)-1]+')'
    s = rewrite(s, 'createVideoMediaCodecBridge'+signature+'V', lambda m: before(m, '    move-object/from16 v1, p2',
        f'''    sget v0, Landroid/os/Build$VERSION;->SDK_INT:I
    const/16 v1, 0x1e
    if-lt v0, v1, :shield_stock
    move-object/from16 v0, p10
    if-nez v0, :shield_stock
    move/from16 v0, p12
    const/4 v1, -0x1
    if-ne v0, v1, :shield_stock
    move-object/from16 v0, p11
    if-eqz v0, :shield_stock
    move-object/from16 v1, p17
    if-eqz v1, :shield_stock
    invoke-static/range {{p0 .. p16}}, {D}->create{inputs}{B}
    move-result-object v0
    if-eqz v0, :shield_stock
    invoke-static {{v1, v0}}, {RESULT}->-$$Nest$fputmMediaCodecBridge({RESULT}{B})V
    const/4 v0, 0x0
    invoke-static {{v1, v0}}, {RESULT}->-$$Nest$fputmErrorMessage({RESULT}Ljava/lang/String;)V
    return-void
    :shield_stock'''))
    def enter(sig, line, code):
        nonlocal s
        s = rewrite(s, sig, lambda m: before(m, '    .line '+str(line)+'\n', guard(code)))
    # Keep restart() -> start(null), and route both through one branch.
    enter('start(Ldev/cobalt/media/MediaCodecBridge$CreateMediaCodecBridgeResult;)Z', 633,
          f'''    invoke-virtual {{v0}}, {D}->start()Z
    move-result v0
    return v0''')
    enter('getInputBuffer(I)Ljava/nio/ByteBuffer;', 801,
          f'''    invoke-virtual {{v0, p1}}, {D}->input(I)Ljava/nio/ByteBuffer;
    move-result-object v0
    return-object v0''')
    enter('getOutputBuffer(I)Ljava/nio/ByteBuffer;', 812, '''    const/4 v0, 0x0
    return-object v0''')
    fmt='Ldev/cobalt/media/MediaCodecBridge$MediaFormatWrapper;'
    s = rewrite(s, 'getOutputFormat()'+fmt, lambda m: before(m,
        '    const-string/jumbo v0, "starboard_media"', guard(f'''    iget-object v0, p0, {B}->mActiveFormat:{fmt}
    return-object v0''')))
    enter('queueInputBuffer(IIIJIZ)I', 823,
          f'''    move v1, p1
    move v2, p2
    move v3, p3
    move-wide v4, p4
    move v6, p6
    invoke-virtual/range {{v0 .. v6}}, {D}->queue(IIIJI)I
    move-result v0
    return v0''')
    # A direct codec has no Android operating-rate parameter. Native timing remains active.
    s = rewrite(s, 'updateOperatingRate()V', lambda m: before(m,
        '    iget-wide v0, p0, '+B+'->mPlaybackRate:D', guard('    return-void')))
    # Keep the original callback fence, finally block and counter resets.
    def flush(m):
        m = before(m,'    iget-object v1, p0, '+B+'->mMediaCodec:',
          f'''    iget-object v1, p0, {B}->mShieldDirect:{D}
    if-eqz v1, :shield_stock
    invoke-virtual {{v1}}, {D}->flush()V
    goto :shield_flushed
    :shield_stock''')
        return before(m, '    :try_end_1\n', '    :shield_flushed\n    nop')
    s = rewrite(s, 'flush()I', flush)
    # Rejoin the stock decrement instruction only for a current, owned output.
    def release_frame(m, args, regs):
        m = before(m, '    iget-object v0, p0, '+B+'->mMediaCodec:',
           guard(f'''    invoke-virtual {{{regs}}}, {D}->release({args})Z
    move-result v0
    if-nez v0, :shield_count
    return-void'''))
        return before(m,'    iget-object v0, p0, '+B+'->mActiveOutputBuffers:', '    :shield_count')
    s = rewrite(s, 'releaseOutputBuffer(IZ)V', lambda m: release_frame(m,'IZ','v0, p1, p2'))
    s = rewrite(s, 'releaseOutputBufferAtTimestamp(IJ)V', lambda m: release_frame(m,'IJ','v0, p1, p2, p3'))
    # The existing release has already unregistered and zeroed the native bridge here.
    return rewrite(s, 'release()V', lambda m: before(m,'    sget v0, Landroid/os/Build$VERSION;->SDK_INT:I',
          guard(f'''    invoke-virtual {{v0}}, {D}->close()V
    return-void''')))


def main(src):
    p = src/'AndroidManifest.xml'
    tree=ET.parse(p)
    root=tree.getroot()
    check(root.get('package')=='io.gh.reisxd.tizentube.cobalt.hdr' and root.get(A+'versionCode')=='203'
          and root.get(A+'versionName')=='2.0.3',
          'expected staged 2.0.3 ARM fork')
    check(any(v.get(A+'name')=='app.hdrtube.local4k.PROBE' for v in root.findall('uses-permission')), 'probe permission')
    check(not list(src.glob('smali*/dev/cobalt/media/ShieldDirect*.smali')), 'duplicate adapter')
    folder=src/'smali_classes2/dev/cobalt/media'
    for name, digest in EXPECTED.items():
        path=folder/(name+'.smali')
        check(path.is_file() and hashlib.sha256(path.read_bytes()).hexdigest()==digest,
              'missing, changed or already patched '+name)
    path=folder/'MediaCodecBridge.smali'
    path.write_text(patch_bridge(path.read_text()))
    queries=root.find('queries')
    if queries is None:
        queries=ET.Element('queries')
        root.insert(0,queries)
    if not any(n.get(A+'authorities')=='app.hdrtube.local4k.probe' for n in queries.findall('provider')):
        ET.SubElement(queries, 'provider', {A+'authorities':'app.hdrtube.local4k.probe'})
        ET.register_namespace('android',A[1:-1])
        tree.write(p, encoding='utf-8', xml_declaration=True)


if __name__=='__main__':
    check(len(sys.argv)==2,'usage: inject.py STAGED_SRC')
    main(Path(sys.argv[1]))
