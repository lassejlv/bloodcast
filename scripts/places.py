"""Build data/places.txt (name, label, time zone) from GeoNames cities and OurAirports."""

import csv
import io
import sys
import unicodedata
import urllib.request
import zipfile

CITIES = "https://download.geonames.org/export/dump/cities15000.zip"
COUNTRIES = "https://download.geonames.org/export/dump/countryInfo.txt"
AIRPORTS = "https://davidmegginson.github.io/ourairports-data/airports.csv"
ALIASES = {
    "utc": ("UTC", "UTC"), "gmt": ("GMT", "UTC"), "zulu": ("UTC", "UTC"),
    "et": ("Eastern Time", "America/New_York"), "est": ("Eastern Time", "America/New_York"), "edt": ("Eastern Time", "America/New_York"), "eastern": ("Eastern Time", "America/New_York"),
    "ct": ("Central Time", "America/Chicago"), "cst": ("Central Time", "America/Chicago"), "cdt": ("Central Time", "America/Chicago"), "central": ("Central Time", "America/Chicago"),
    "mt": ("Mountain Time", "America/Denver"), "mst": ("Mountain Time", "America/Denver"), "mountain": ("Mountain Time", "America/Denver"),
    "pt": ("Pacific Time", "America/Los_Angeles"), "pst": ("Pacific Time", "America/Los_Angeles"), "pdt": ("Pacific Time", "America/Los_Angeles"), "pacific": ("Pacific Time", "America/Los_Angeles"),
    "cet": ("Central European Time", "Europe/Paris"), "cest": ("Central European Time", "Europe/Paris"), "eet": ("Eastern European Time", "Europe/Helsinki"),
    "bst": ("British Time", "Europe/London"), "ist": ("India", "Asia/Kolkata"), "jst": ("Japan", "Asia/Tokyo"), "kst": ("South Korea", "Asia/Seoul"),
    "aest": ("Australian Eastern Time", "Australia/Sydney"), "aedt": ("Australian Eastern Time", "Australia/Sydney"),
    "nyc": ("New York", "America/New_York"), "new york": ("New York", "America/New_York"), "ny": ("New York", "America/New_York"), "sf": ("San Francisco", "America/Los_Angeles"), "la": ("Los Angeles", "America/Los_Angeles"),
    "silicon valley": ("Silicon Valley", "America/Los_Angeles"), "vegas": ("Las Vegas", "America/Los_Angeles"), "dc": ("Washington", "America/New_York"), "washington dc": ("Washington", "America/New_York"),
    "ldn": ("London", "Europe/London"), "cph": ("Copenhagen", "Europe/Copenhagen"), "københavn": ("Copenhagen", "Europe/Copenhagen"), "danmark": ("Denmark", "Europe/Copenhagen"),
    "uk": ("United Kingdom", "Europe/London"), "england": ("England", "Europe/London"), "scotland": ("Scotland", "Europe/London"), "wales": ("Wales", "Europe/London"), "britain": ("United Kingdom", "Europe/London"),
    "usa": ("New York", "America/New_York"), "us": ("New York", "America/New_York"), "california": ("California", "America/Los_Angeles"), "texas": ("Texas", "America/Chicago"), "florida": ("Florida", "America/New_York"), "hawaii": ("Hawaii", "Pacific/Honolulu"), "alaska": ("Alaska", "America/Anchorage"),
    "uae": ("Dubai", "Asia/Dubai"), "bali": ("Bali", "Asia/Makassar"), "korea": ("South Korea", "Asia/Seoul"), "holland": ("Netherlands", "Europe/Amsterdam"), "turkey": ("Turkey", "Europe/Istanbul"), "kiev": ("Kyiv", "Europe/Kyiv"),
    "sverige": ("Sweden", "Europe/Stockholm"), "norge": ("Norway", "Europe/Oslo"), "tyskland": ("Germany", "Europe/Berlin"), "frankrig": ("France", "Europe/Paris"), "spanien": ("Spain", "Europe/Madrid"), "italien": ("Italy", "Europe/Rome"), "island": ("Iceland", "Atlantic/Reykjavik"), "grønland": ("Greenland", "America/Nuuk"), "greenland": ("Greenland", "America/Nuuk"), "færøerne": ("Faroe Islands", "Atlantic/Faroe"),
}
BUSIEST = {"US": "New York City", "CA": "Toronto", "AU": "Sydney", "BR": "São Paulo", "RU": "Moscow", "MX": "Mexico City", "ID": "Jakarta", "KZ": "Almaty", "CN": "Shanghai"}


def fetch(url):
    request = urllib.request.Request(url, headers={"User-Agent": "cuebar"})
    with urllib.request.urlopen(request) as reply:
        return reply.read()


def plain(text):
    return "".join(c for c in unicodedata.normalize("NFD", text) if not unicodedata.combining(c)).lower()


archive = zipfile.ZipFile(io.BytesIO(fetch(CITIES)))
cities = [line.split("\t") for line in archive.read("cities15000.txt").decode().splitlines()]
cities.sort(key=lambda c: -int(c[14] or 0))
places = dict(ALIASES)
lead = {}
for c in cities:
    lead.setdefault((c[8], plain(c[1])), c)
    if int(c[14] or 0) < 150000 and c[7] != "PPLC":
        continue
    for name in {c[1].lower(), plain(c[1]), plain(c[2]), plain(c[2]).replace(" city", "")}:
        if len(name) > 2:
            places.setdefault(name, (c[1], c[17]))
for line in fetch(COUNTRIES).decode().splitlines():
    if line.startswith("#"):
        continue
    f = line.split("\t")
    city = lead.get((f[0], plain(BUSIEST.get(f[0], f[5]))))
    if city:
        places.setdefault(plain(f[4]), (f[4], city[17]))
for a in csv.DictReader(io.StringIO(fetch(AIRPORTS).decode())):
    if a["type"] != "large_airport" or a["scheduled_service"] != "yes" or len(a["iata_code"]) != 3:
        continue
    y, x = float(a["latitude_deg"]), float(a["longitude_deg"])
    near = min((c for c in cities if c[8] == a["iso_country"]), key=lambda c: (float(c[4]) - y) ** 2 + (float(c[5]) - x) ** 2, default=None)
    if near:
        places.setdefault(a["iata_code"].lower(), (f'{a["municipality"] or near[1]} {a["iata_code"]}', near[17]))
sys.stdout.write("".join(f"{name}\t{label}\t{zone}\n" for name, (label, zone) in sorted(places.items())))
