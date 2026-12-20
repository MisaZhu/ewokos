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

The Video host decodes the bundled MJPEG in EwokOS using libgraph. The
original app requests muted playback. The host does not provide audio or
a general network or H.264 stack. The fixture is the MDN CC0 clip
[flower.mp4](https://interactive-examples.mdn.mozilla.net/media/cc0-videos/flower.mp4)
with source SHA-256 0cd83d944a6ca7822b4a8306cecc60a36e859b041f6702c6a1ad9ead78924451.
The distributed derivative contains 50 frames at 10 fps.

```sh
ffmpeg -i flower.mp4 -an -vf scale=320:180,fps=10 -q:v 6 -f mjpeg res/flower.mjpg
```
