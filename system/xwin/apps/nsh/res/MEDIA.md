# Offline Gallery media

The WebView host implements a small text, button and CSS subset. Inline
scripts use the application's own JS realm and must be trusted, just like
the application TSX. Never supply arbitrary remote markup as inline HTML.
The site tab uses static heading and paragraph text extracted from
[Native Shell](https://nsh.dev) and [Gallery](https://nsh.dev/gallery)
by Longbridge (Apache-2.0, see LICENSE-APACHE). Regenerate offline.json
with python3 cache-site.py home.html gallery.html in the app directory.
The cache does not execute site scripts or perform live requests.

The Video host decodes the bundled MJPEG in EwokOS using libgraph. The
original app requests muted playback. The host does not provide audio or
a general network or H.264 stack. The fixture is the MDN CC0 clip
[flower.mp4](https://interactive-examples.mdn.mozilla.net/media/cc0-videos/flower.mp4)
with source SHA-256 0cd83d944a6ca7822b4a8306cecc60a36e859b041f6702c6a1ad9ead78924451.
The distributed derivative contains 50 frames at 10 fps.

```sh
ffmpeg -i flower.mp4 -an -vf scale=320:180,fps=10 -q:v 6 -f mjpeg res/flower.mjpg
```
