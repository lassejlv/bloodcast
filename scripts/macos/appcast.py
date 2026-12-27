"""Print the Sparkle feed for one signed release."""

import os
import sys
from email.utils import formatdate
from xml.sax.saxutils import escape, quoteattr

version, archive, signature = sys.argv[1:]
tag = os.environ.get("TAG") or f"v{version}"
notes = os.environ.get("RELEASE_NOTES", "").strip() or f"Bloodcast {version}"
repo = "https://github.com/vestergaardtechnology/bloodcast/releases"
url = f"{repo}/download/{tag}/{os.path.basename(archive)}"

print(f"""<?xml version="1.0" encoding="utf-8"?>
<rss version="2.0" xmlns:sparkle="http://www.andymatuschak.org/xml-namespaces/sparkle">
  <channel>
    <title>Bloodcast</title>
    <item>
      <title>Bloodcast {version}</title>
      <pubDate>{formatdate()}</pubDate>
      <link>{escape(f"{repo}/tag/{tag}")}</link>
      <sparkle:version>{version}</sparkle:version>
      <sparkle:shortVersionString>{version}</sparkle:shortVersionString>
      <sparkle:minimumSystemVersion>26.0</sparkle:minimumSystemVersion>
      <sparkle:hardwareRequirements>arm64</sparkle:hardwareRequirements>
      <description sparkle:format="markdown">{escape(notes)}</description>
      <enclosure url={quoteattr(url)} length="{os.path.getsize(archive)}" type="application/octet-stream" sparkle:edSignature={quoteattr(signature)}/>
    </item>
  </channel>
</rss>""")
