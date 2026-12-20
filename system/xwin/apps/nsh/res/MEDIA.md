# Offline Gallery media

WebView embeds the EwokOS EWebView engine from projects/browser/libs/ewebview.
Use recursive submodule checkout including mario_js. HTML is parsed by Gumbo,
laid out with litehtml and painted into an xserverd-backed surface. Inline pages
run in a separate Mario VM with an in-memory file and no network requests.
The site tab reads HTML snapshots of [Native Shell](https://nsh.dev) and
[Gallery](https://nsh.dev/gallery) by Longbridge (Apache-2.0, see LICENSE-APACHE).
External stylesheets and images are unavailable offline. Pass network={true}
on a URL WebView for live requests on a networked guest. URL scripts are disabled.
The user-agent stylesheet is from EwokOS xBrowser.

The Video host uses the FFmpeg port in the projects submodule to decode
local files. The original Gallery URL maps to the unchanged MDN CC0
[flower.mp4](https://interactive-examples.mdn.mozilla.net/media/cc0-videos/flower.mp4)
with SHA-256 0cd83d944a6ca7822b4a8306cecc60a36e859b041f6702c6a1ad9ead78924451.
This file contains H.264 High 960 × 540 and a silent stereo AAC stream.
The player also accepts trusted absolute local file paths. It supports
one video at a time, demuxes synchronously and converts decoded audio to
48 kHz signed 16-bit stereo for /dev/sound0. The original demo is muted.
Streaming URLs, hardware acceleration and precise A/V synchronization
are outside this implementation.

Initialize the projects submodule before building. The NSH make target
uses projects/video/libs/ffmpeg/lib/ewok.mk if the SDK lacks FFmpeg.
The linked FFmpeg libraries are LGPL 2.1 or later. See LICENSE-FFMPEG
and the source in the projects checkout pinned by this repository.

Run python3 porting.qemu/test_nsh_video.py --hvf --output /tmp/video
from the repository root. Host ffmpeg generates an extra fixture by
copying the H.264 track and replacing silent audio with an AAC test
tone. The second boot unmutes only this fixture in a disposable test
image and checks the PCM sent through QEMU's WAV output.
