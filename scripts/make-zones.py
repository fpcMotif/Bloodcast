#!/usr/bin/env python3
"""Write zone_rules.blood from this system's time zone data (/usr/share/zoneinfo, public domain).

Run it before a release, on a system whose tzdata is current. To let the calculator know another place, add it to
PLACES: a name as it is shown, and after each `=` another way to write it. A `*` marks names that are ordinary
words too: they count only after `in`.
"""
import datetime
import os
import pathlib
import re
import time
import zoneinfo

DATA = pathlib.Path("/usr/share/zoneinfo")

PLACES = {
    # The Americas
    "America/New_York": "New York=nyc=ny=new york city=manhattan=brooklyn,Eastern Time=et=eastern=east coast,Washington=washington dc=dc,Boston,Miami,Atlanta,Philadelphia=philly,Orlando,Tampa,Charlotte,Raleigh,Pittsburgh,Cleveland,Columbus,Cincinnati,Baltimore,Richmond,Buffalo,Jacksonville,Connecticut,Delaware,Maine,Maryland,Massachusetts,New Hampshire,New Jersey,North Carolina,Ohio,Pennsylvania,Rhode Island,South Carolina,Vermont,Virginia,West Virginia",
    "America/Detroit": "Michigan",
    "America/Chicago": "Central Time=ct=central,Houston,Dallas,Austin,San Antonio,Fort Worth,New Orleans,Minneapolis,Milwaukee,St Louis=saint louis,Kansas City,Nashville,Memphis,Oklahoma City,Omaha,Birmingham Alabama,Texas=tx,Illinois,Alabama,Arkansas,Iowa,Louisiana,Minnesota,Mississippi,Missouri,Oklahoma,Wisconsin,Tennessee,*Mobile",
    "America/Denver": "Mountain Time=mt=mountain,Salt Lake City=slc,Albuquerque,Colorado Springs,Colorado,Utah,New Mexico,Wyoming,Montana,*Boulder",
    "America/Phoenix": "Arizona,Tucson,Scottsdale",
    "America/Los_Angeles": "Los Angeles=la=l a=lax,Pacific Time=pt=pacific=west coast,San Francisco=sf=sfo=bay area,San Diego,San Jose,Seattle,Portland,Las Vegas=vegas,Sacramento,Oakland,Palo Alto,Cupertino,Mountain View,California=cali,Washington State,Nevada,Oregon",
    "America/Anchorage": "Alaska",
    "Pacific/Honolulu": "Hawaii,Waikiki,Maui",
    "America/Toronto": "Ottawa,Montreal,Quebec=quebec city,Ontario",
    "America/Vancouver": "British Columbia=bc,*Victoria",
    "America/Edmonton": "Calgary,Alberta",
    "America/Winnipeg": "Manitoba",
    "America/Regina": "Saskatchewan,Saskatoon",
    "America/Halifax": "Nova Scotia,New Brunswick",
    "America/St_Johns": "Newfoundland",
    "America/Mexico_City": "Mexico City=cdmx,Mexico,Guadalajara",
    "America/Sao_Paulo": "Sao Paulo,Brazil,Rio de Janeiro=rio,Brasilia",
    "America/Argentina/Buenos_Aires": "Buenos Aires,Argentina",
    "America/Santiago": "Chile",
    "America/Bogota": "Colombia,Medellin",
    "America/Lima": "Peru",
    "America/Caracas": "Venezuela",
    "America/Guayaquil": "Ecuador,Quito",
    "America/La_Paz": "Bolivia",
    "America/Montevideo": "Uruguay",
    "America/Asuncion": "Paraguay",
    "America/Tegucigalpa": "Honduras",
    "America/Managua": "Nicaragua",
    "America/Santo_Domingo": "Dominican Republic,Punta Cana",
    "America/Port-au-Prince": "Port au Prince,Haiti",
    "America/Port_of_Spain": "Trinidad=trinidad and tobago",
    "America/Nassau": "Bahamas",
    "America/Puerto_Rico": "San Juan",
    "America/Nuuk": "Greenland",
    # Europe
    "Europe/London": "UK=u k=united kingdom=great britain=britain,England,Scotland,Wales,Edinburgh,Glasgow,Manchester,Birmingham,Liverpool,Leeds,Bristol,Cardiff,Oxford,Cambridge,Northern Ireland,*Reading,*Bath",
    "Europe/Dublin": "Ireland,*Cork,Galway",
    "Europe/Paris": "France,Lyon,Marseille,Toulouse,Bordeaux,Strasbourg,Lille,*Nice",
    "Europe/Berlin": "Germany,Munich=munchen,Hamburg,Frankfurt,Cologne=koln,Stuttgart,Dusseldorf,Leipzig,Dresden",
    "Europe/Madrid": "Spain,Barcelona,Valencia,Seville,Malaga,Mallorca,Ibiza,Bilbao",
    "Atlantic/Canary": "Canary Islands,Tenerife,Gran Canaria",
    "Europe/Lisbon": "Portugal,Porto",
    "Europe/Rome": "Italy,Milan,Naples,Florence,Venice,Turin,Bologna",
    "Europe/Zurich": "Switzerland,Geneva,Basel,Bern",
    "Europe/Vienna": "Austria,Salzburg",
    "Europe/Amsterdam": "Netherlands=the netherlands=holland,Rotterdam,The Hague,Eindhoven",
    "Europe/Brussels": "Belgium,Antwerp",
    "Europe/Copenhagen": "Denmark",
    "Europe/Stockholm": "Sweden,Gothenburg",
    "Europe/Oslo": "Norway,Bergen",
    "Europe/Helsinki": "Finland",
    "Atlantic/Reykjavik": "Iceland",
    "Europe/Tallinn": "Estonia",
    "Europe/Riga": "Latvia",
    "Europe/Vilnius": "Lithuania",
    "Europe/Warsaw": "Poland,Krakow,Wroclaw,Gdansk",
    "Europe/Prague": "Czechia=czech republic,Brno",
    "Europe/Bratislava": "Slovakia",
    "Europe/Budapest": "Hungary",
    "Europe/Ljubljana": "Slovenia",
    "Europe/Zagreb": "Croatia,Dubrovnik,*Split",
    "Europe/Belgrade": "Serbia",
    "Europe/Sarajevo": "Bosnia",
    "Europe/Skopje": "North Macedonia",
    "Europe/Podgorica": "Montenegro",
    "Europe/Tirane": "Albania,Tirana",
    "Europe/Athens": "Greece,Thessaloniki",
    "Europe/Sofia": "Bulgaria",
    "Europe/Bucharest": "Romania",
    "Europe/Chisinau": "Moldova",
    "Europe/Kyiv": "Ukraine,Lviv",
    "Europe/Minsk": "Belarus",
    "Europe/Moscow": "St Petersburg=saint petersburg",
    "Europe/Istanbul": "Ankara,*Turkey=turkiye",
    "Asia/Nicosia": "Cyprus",
    # Africa and the Middle East
    "Africa/Cairo": "Egypt,Alexandria",
    "Africa/Casablanca": "Morocco,Marrakesh=marrakech,Rabat",
    "Africa/Algiers": "Algeria",
    "Africa/Tunis": "Tunisia",
    "Africa/Lagos": "Nigeria,Abuja",
    "Africa/Accra": "Ghana",
    "Africa/Dakar": "Senegal",
    "Africa/Abidjan": "Ivory Coast",
    "Africa/Nairobi": "Kenya",
    "Africa/Addis_Ababa": "Ethiopia",
    "Africa/Kampala": "Uganda",
    "Africa/Dar_es_Salaam": "Tanzania,Zanzibar",
    "Africa/Kigali": "Rwanda",
    "Africa/Johannesburg": "South Africa,Cape Town,Pretoria,Durban",
    "Africa/Harare": "Zimbabwe",
    "Africa/Lusaka": "Zambia",
    "Africa/Windhoek": "Namibia",
    "Africa/Ndjamena": "*Chad",
    "Indian/Antananarivo": "Madagascar",
    "Asia/Dubai": "UAE=u a e=united arab emirates=emirates,Abu Dhabi",
    "Asia/Riyadh": "Saudi Arabia=saudi,Jeddah,Mecca",
    "Asia/Qatar": "Doha",
    "Asia/Muscat": "Oman",
    "Asia/Jerusalem": "Israel,Haifa",
    "Asia/Beirut": "Lebanon",
    "Asia/Amman": "*Jordan",
    "Asia/Damascus": "Syria",
    "Asia/Baghdad": "Iraq",
    "Asia/Tehran": "Iran",
    "Asia/Tbilisi": "*Georgia",
    "Asia/Yerevan": "Armenia",
    "Asia/Baku": "Azerbaijan",
    # Asia and the Pacific
    "Asia/Kabul": "Afghanistan",
    "Asia/Karachi": "Pakistan,Lahore,Islamabad",
    "Asia/Kolkata": "India,Mumbai=bombay,Delhi=new delhi,Bangalore=bengaluru,Hyderabad,Chennai=madras,Pune,Ahmedabad,Jaipur,Goa",
    "Asia/Colombo": "Sri Lanka",
    "Asia/Kathmandu": "Nepal",
    "Asia/Dhaka": "Bangladesh",
    "Asia/Thimphu": "Bhutan",
    "Asia/Yangon": "Myanmar=burma",
    "Asia/Almaty": "Kazakhstan,Astana",
    "Asia/Tashkent": "Uzbekistan",
    "Asia/Bangkok": "Thailand,Phuket,Chiang Mai",
    "Asia/Ho_Chi_Minh": "Ho Chi Minh City,Vietnam,Hanoi",
    "Asia/Phnom_Penh": "Cambodia",
    "Asia/Vientiane": "Laos",
    "Asia/Kuala_Lumpur": "Malaysia,Penang",
    "Asia/Jakarta": "Indonesia",
    "Asia/Makassar": "Bali,Denpasar",
    "Asia/Manila": "Philippines=the philippines,Cebu",
    "Asia/Shanghai": "China,Beijing=peking,Shenzhen,Guangzhou,Chengdu,Hangzhou,Wuhan",
    "Asia/Hong_Kong": "Hong Kong=hongkong=hk",
    "Asia/Taipei": "Taiwan",
    "Asia/Tokyo": "Japan,Osaka,Kyoto,Yokohama,Nagoya,Sapporo,Fukuoka",
    "Asia/Seoul": "South Korea=korea,Busan",
    "Asia/Pyongyang": "North Korea",
    "Asia/Ulaanbaatar": "Mongolia",
    "Australia/Sydney": "New South Wales=nsw",
    "Australia/Hobart": "Tasmania",
    "Australia/Brisbane": "Queensland,Gold Coast,Cairns",
    "Australia/Adelaide": "South Australia",
    "Australia/Perth": "Western Australia",
    "Pacific/Auckland": "New Zealand=nz,Wellington,Christchurch,Queenstown",
    "Pacific/Port_Moresby": "Papua New Guinea",
    "Pacific/Easter": "Easter Island",
    "Pacific/Wake": "Wake Island",
    "Indian/Christmas": "Christmas Island",
}
# Names from the data that nobody means by that word. The zone itself is kept, since it may be the local one.
NO_PLACE = """Easter Wake Christmas Center Troll Knox Casey Davis Palmer Vostok Midway Beulah Marengo Vevay Winamac
Petersburg Currie West North South ACT LHI NSW Act East General Rothera Mawson Syowa McMurdo South_Pole Macquarie
Reunion Jersey Nome Creston Enderbury Kanton Eucla Cocos Chagos Comoro Tell_City New_Salem Noronha Acre
DeNoronha Continental EasterIsland Central Eastern Mountain Pacific Atlantic Newfoundland Saskatchewan Yukon Samoa
Aleutian Arizona East-Indiana Hawaii Michigan Indiana-Starke Alaska BajaNorte BajaSur Yancowinna Lindeman
Monticello Vincennes Dawson Bissau Lord_Howe Efate""".split()


def minutes(text, default):
    if not text:
        return default
    sign = -1 if text[0] == "-" else 1
    parts = [int(p) for p in text.lstrip("+-").split(":")]
    return sign * (parts[0] * 60 + (parts[1] if len(parts) > 1 else 0))


def rule(zone):
    """The POSIX rule at the end of a zone file, as minutes ahead of UTC and the two changes of the clock."""
    posix = (DATA / zone).read_bytes().rsplit(b"\n", 2)[1].decode()
    name = r"(?:<[^>]+>|[A-Za-z]+)"
    m = re.fullmatch(rf"{name}([-+\d:]+)(?:{name}([-+\d:]*),M([\d.]+)/?([-\d:]*),M([\d.]+)/?([-\d:]*))?", posix)
    if not m:
        raise SystemExit(f"{zone}: cannot read {posix}")
    standard = -minutes(m[1], 0)
    out = [standard]
    if m[3]:
        out += [-minutes(m[2], -standard - 60)]
        for day, at in ((m[3], m[4]), (m[5], m[6])):
            out += [*map(int, day.split(".")), minutes(at, 120)]
    return " ".join(map(str, out))


def before(zone):
    """What holds instead until the rule applies: hours since 1970 and minutes ahead of UTC, or nothing."""
    os.environ["TZ"] = (DATA / zone).read_bytes().rsplit(b"\n", 2)[1].decode()
    time.tzset()
    now = int(time.time()) // 3600
    real = zoneinfo.ZoneInfo(zone)
    apart = []
    for h in range(now, now + 24 * 365 * 3):
        ahead = datetime.datetime.fromtimestamp(h * 3600, real).utcoffset().total_seconds()
        if ahead != time.localtime(h * 3600).tm_gmtoff:
            apart.append((h, int(ahead) // 60))
    if not apart:
        return ""
    if apart[0][0] != now or apart[-1][0] - now >= len(apart) or len({m for _, m in apart}) > 1:
        raise SystemExit(f"{zone}: its rules change in a way that zone_rules.blood cannot say")
    return f"{apart[-1][0] + 1} {apart[0][1]}"


def main():
    version = (DATA / "tzdata.zi").read_text().split("\n", 1)[0].split()[-1]
    ids = []
    for line in (DATA / "tzdata.zi").read_text().splitlines():
        part = line.split()
        if line.startswith("Z "):
            ids.append(part[1])
        elif line.startswith("L "):
            ids.append(part[2])
    groups = {}
    for zone in sorted(ids):
        if zone.startswith("Etc/") or "/" not in zone:
            continue
        mark = "~" if zone.split("/")[-1] in NO_PLACE else ""
        names, places = groups.setdefault((rule(zone), before(zone)), ([], []))
        names.append(mark + zone)
        if PLACES.get(zone):
            places += PLACES[zone].split(",")
    unknown = set(PLACES) - set(ids)
    if unknown:
        raise SystemExit(f"no such zones: {unknown}")
    lines = ["|".join((r, b, " ".join(i), ",".join(p))) for (r, b), (i, p) in groups.items()]
    text = "\n".join(lines)
    out = pathlib.Path(__file__).parent.parent / "zone_rules.blood"
    out.write_text(
        f"/// Time zones, written by `scripts/make-zones.py` from version {version} of the public time zone data.\n"
        "namespace bloodcast\n\n"
        "/// A line for all zones that share their rules: minutes ahead of UTC, and with summer time those then, and\n"
        "/// the month, week, weekday and minute of both changes. Then what holds until an hour since 1970 instead, the\n"
        "/// zones, with a `~` before those whose name is no place, and more places.\n"
        f'priv const ZONES: str = """\n{text}\n"""\n'
    )
    print(f"{len(lines)} rules, {len(text)} bytes, tzdata {version}")


main()
