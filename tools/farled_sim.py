#!/usr/bin/env python3
"""Farled test feed: a TCP NMEA 0183 server with an own ship and AIS targets.

Usage:  python3 tools/farled_sim.py [port]          (default port 4001)

In Farled/OpenCPN add a connection: Network, TCP, address 127.0.0.1, the port.
Own ship sails from the Gothenburg harbour towards Vinga; three AIS targets
move around it, one of them on a near collision course. All data is invented.
"""

import math
import socket
import sys
import threading
import time

PORT = int(sys.argv[1]) if len(sys.argv) > 1 else 4001

# Own ship track (lat, lon), Göta älv out towards Vinga.
TRACK = [(57.6990, 11.9150), (57.6905, 11.8980), (57.6870, 11.8650),
         (57.6745, 11.8205), (57.6600, 11.7600), (57.6330, 11.6050)]
SOG = 11.0  # knots


def checksum(body):
    c = 0
    for ch in body:
        c ^= ord(ch)
    return "%02X" % c


def nmea(body):
    return "$%s*%s\r\n" % (body, checksum(body))


def dm(value, is_lat):
    hemi = ("N" if value >= 0 else "S") if is_lat else ("E" if value >= 0 else "W")
    value = abs(value)
    d = int(value)
    m = (value - d) * 60
    return ("%02d%07.4f" % (d, m) if is_lat else "%03d%07.4f" % (d, m)), hemi


def rmc(lat, lon, sog, cog):
    t = time.gmtime()
    la, lah = dm(lat, True)
    lo, loh = dm(lon, False)
    return nmea("GPRMC,%s,A,%s,%s,%s,%s,%.1f,%.1f,%s,,,A" % (
        time.strftime("%H%M%S.00", t), la, lah, lo, loh, sog, cog,
        time.strftime("%d%m%y", t)))


def hdt(h):
    return nmea("HEHDT,%.1f,T" % h)


def gga(lat, lon):
    t = time.gmtime()
    la, lah = dm(lat, True)
    lo, loh = dm(lon, False)
    return nmea("GPGGA,%s,%s,%s,%s,%s,2,09,0.9,12.0,M,35.0,M,," % (
        time.strftime("%H%M%S.00", t), la, lah, lo, loh))


# --- AIS encoding ---------------------------------------------------------

def bits(value, n):
    if value < 0:
        value += 1 << n
    return format(value, "0%db" % n)


def sixbit_text(s, n_chars):
    s = s.upper().ljust(n_chars, "@")[:n_chars]
    out = ""
    for ch in s:
        c = ord(ch)
        if c >= 64:
            c -= 64
        out += bits(c, 6)
    return out


def armour(bitstr):
    pad = (6 - len(bitstr) % 6) % 6
    bitstr += "0" * pad
    out = ""
    for i in range(0, len(bitstr), 6):
        v = int(bitstr[i:i + 6], 2)
        v += 48
        if v > 87:
            v += 8
        out += chr(v)
    return out, pad


def vdm(bitstr):
    payload, pad = armour(bitstr)
    body = "AIVDM,1,1,,A,%s,%d" % (payload, pad)
    return "!%s*%s\r\n" % (body, checksum(body))


def msg1(mmsi, lat, lon, sog, cog, hdg):
    b = bits(1, 6) + bits(0, 2) + bits(mmsi, 30) + bits(0, 4) + bits(-128, 8)
    b += bits(int(round(sog * 10)), 10) + bits(1, 1)
    b += bits(int(round(lon * 600000)), 28) + bits(int(round(lat * 600000)), 27)
    b += bits(int(round(cog * 10)), 12) + bits(int(round(hdg)) % 360, 9)
    b += bits(time.gmtime().tm_sec, 6) + bits(0, 2) + bits(0, 3) + bits(0, 1)
    b += bits(0, 19)
    return vdm(b)


def msg5_parts(mmsi, callsign, name, shiptype, length, beam, dest):
    b = bits(5, 6) + bits(0, 2) + bits(mmsi, 30) + bits(0, 2) + bits(0, 30)
    b += sixbit_text(callsign, 7) + sixbit_text(name, 20) + bits(shiptype, 8)
    b += bits(length // 2, 9) + bits(length - length // 2, 9)
    b += bits(beam // 2, 6) + bits(beam - beam // 2, 6)
    b += bits(1, 4) + bits(12, 4) + bits(24, 5) + bits(0, 5) + bits(0, 6)
    b += bits(60, 8) + sixbit_text(dest, 20) + bits(0, 1) + bits(0, 1)
    payload, pad = armour(b)
    half = len(payload) // 2
    out = ""
    for i, (part, p) in enumerate(((payload[:half], 0), (payload[half:], pad))):
        body = "AIVDM,2,%d,3,A,%s,%d" % (i + 1, part, p)
        out += "!%s*%s\r\n" % (body, checksum(body))
    return out


# --- Simulation -------------------------------------------------------------

def leg_lengths():
    out = []
    for (a, b) in zip(TRACK, TRACK[1:]):
        out.append(dist_nm(a, b))
    return out


def dist_nm(a, b):
    dlat = (b[0] - a[0]) * 60
    dlon = (b[1] - a[1]) * 60 * math.cos(math.radians((a[0] + b[0]) / 2))
    return math.hypot(dlat, dlon)


def bearing(a, b):
    dlat = (b[0] - a[0])
    dlon = (b[1] - a[1]) * math.cos(math.radians((a[0] + b[0]) / 2))
    return (math.degrees(math.atan2(dlon, dlat)) + 360) % 360


def own_ship(t):
    s = (t * SOG / 3600.0) % sum(leg_lengths())
    for (a, b), L in zip(zip(TRACK, TRACK[1:]), leg_lengths()):
        if s <= L:
            f = s / L
            return (a[0] + (b[0] - a[0]) * f, a[1] + (b[1] - a[1]) * f,
                    bearing(a, b))
        s -= L
    return TRACK[-1][0], TRACK[-1][1], 0.0


def move(lat, lon, cog, sog, secs):
    d = sog * secs / 3600.0
    return (lat + d * math.cos(math.radians(cog)) / 60,
            lon + d * math.sin(math.radians(cog)) / 60 /
            math.cos(math.radians(lat)))


TARGETS = [
    # mmsi, name, callsign, type, length, beam, dest, start lat/lon, cog, sog
    (265547250, "STENA EXAMPLE", "SFAKE", 60, 220, 30, "FREDERIKSHAVN",
     (57.6760, 11.8000), 55.0, 14.0),
    (265123456, "ALVSNABBEN TEST", "SFAK2", 60, 30, 8, "LINDHOLMEN",
     (57.6930, 11.9300), 250.0, 8.0),
    (219000999, "NORDIC TANKER", "OFAKE", 80, 140, 22, "SKAGEN",
     (57.6400, 11.6600), 70.0, 9.0),
]


def handle(conn):
    t0 = time.time()
    n = 0
    try:
        while True:
            t = time.time() - t0 + 600  # start a bit into the trip
            lat, lon, cog = own_ship(t)
            out = rmc(lat, lon, SOG, cog) + gga(lat, lon) + hdt((cog + 3) % 360)
            for mmsi, name, cs, typ, L, B, dest, p0, tcog, tsog in TARGETS:
                tl, tn = move(p0[0], p0[1], tcog, tsog, time.time() - t0)
                out += msg1(mmsi, tl, tn, tsog, tcog, tcog)
                if n % 10 == 0:
                    out += msg5_parts(mmsi, cs, name, typ, L, B, dest)
            conn.sendall(out.encode("ascii"))
            n += 1
            time.sleep(1)
    except OSError:
        pass
    finally:
        conn.close()


def main():
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("0.0.0.0", PORT))
    srv.listen(5)
    print("Farled test feed on TCP port %d" % PORT)
    while True:
        conn, addr = srv.accept()
        threading.Thread(target=handle, args=(conn,), daemon=True).start()


if __name__ == "__main__":
    main()
