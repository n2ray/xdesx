#!/usr/bin/env python3
"""Generate the five capability resources the Mac client sends, from the facts we measured ourselves.

    python3 tools/screenshare/capabilities.py            # writes lorie-app/src/main/assets/screenshare/
    python3 tools/screenshare/capabilities.py --check    # exits 1 if the committed resources differ

Every value below is either a field of Apple's message formats (a protocol fact), a number our own tests on an M4
produced, or a value this client picks because it decodes exactly that. The provenance of each is in
docs/mac-share-provenance.md; the M4 records are the notes of the private prototype (rev/NOTES.md, "macOS 27.0.1 的
1080p 视频描述") — no offer captured from another project's source is used or reproduced here.

The resources:

  display      RFB display configuration (0x1d): one virtual display, one 60 Hz mode. The viewer patches the size and
               the panel's millimetres per connection (DirectSession.displayConfig); the mode here is the template.
  viewer       ViewerInfo (0x21) and its follow-up (0x12): who is asking, and which daemon features it wants.
  encodings    SetEncodings: the record layer key (1103) and the two high-performance media encodings (1010, 1011).
  group        The SRP prime the Mac must offer: RFC 3526 section 5, the 4096-bit MODP group.
  media-profile.json
               What MediaOffer.java encodes into the 0x1c media configuration, field by field.

Apple's numbers in the media profile are the ones the Mac itself negotiated on our 1080p test (rev/NOTES.md): payload
type 123 is the H.264 bank and 100 the HEVC bank, the video description's field 4 and 5 are the width and the height,
field 2 is zero, field 8 is 255, one tile, and an offer of that shape yields txMaxBitrate 60000000. Everything the
old profile declared beyond that — ten bandwidth tiers, a second 4:4:4 format in each codec bank, and the two encoder
option strings — is gone: we decode 4:2:0 only, we cannot choose a bandwidth mode, and the Mac builds the encoder
configuration from the offer and ignored those strings (an HEVC offer carrying the H.264 string decoded fine).
"""
from pathlib import Path
import json
import re
import struct
import sys

HERE = Path(__file__).resolve().parent
ASSETS = HERE.parents[1] / "lorie-app/src/main/assets/screenshare"

# --- viewer --------------------------------------------------------------------------------------------------------
# ViewerInfo: type, pad, message size, one, then (app id, app major.minor.patch, OS major.minor.patch) and a 32-octet
# word of daemon feature switches. The word is the one whose interoperability we measured; its bits address message
# types, of which this client sends the framebuffer update request and handles updates (0), session changes (20) and
# the clipboard (31) - the others are part of the same word and change what the daemon offers, not what we send.
VIEWER_FEATURES = (0, 2, 3, 20, 21, 30, 31, 32, 34, 35, 73)
# Sent right after ViewerInfo. A follow-up of zeros makes the daemon close the connection; these four fields are what
# our measured connection sent.
VIEWER_FOLLOWUP = (1, 1, 1, 1)


def viewer():
    features = bytearray(32)
    for feature in VIEWER_FEATURES:
        features[feature // 8] |= 128 >> (feature % 8)
    info = struct.pack(">BBHH7I", 33, 0, 62, 1, 2, 6, 2, 0, 26, 3, 1) + features
    followup = struct.pack(">BBHHHII", 18, 0, *VIEWER_FOLLOWUP, 0x0a000001)
    return info + followup


# --- display -------------------------------------------------------------------------------------------------------
# DisplayInfo: size, name (120 octets), display flags (1: the size can change), display type (0: virtual), panel
# millimetres, largest size, current and preferred mode index, a reserved 7, the mode count, then the modes: the frame
# buffer in pixels, the desktop in points, the refresh rate and a reserved word.
DISPLAY_NAME = b"XDesk"
DISPLAY_MILLIMETRES = (344.0, 194.0)   # a 16:10 panel; the viewer recomputes them for the picture's own shape
DISPLAY_LARGEST = (1920, 1080)         # raised per connection to what the phone's screen can hold (3840x2160 at most)
DISPLAY_MODE = (1920, 1080, 1920, 1080, 60.0)   # frame buffer, desktop (equal: no HiDPI), Hz


def display():
    mode = struct.pack(">4IdI", *DISPLAY_MODE, 0)
    info = struct.pack(">H120sIIffIIHHIH", 156 + len(mode), DISPLAY_NAME, 1, 0,
                       *DISPLAY_MILLIMETRES, *DISPLAY_LARGEST, 0, 0, 7, 1) + mode
    return struct.pack(">BBHHHI", 29, 0, len(info) + 8, 1, 1, 0) + info


# --- encodings -----------------------------------------------------------------------------------------------------
# 1103 is the record layer's key (the session's encrypted control channel), 1010 and 1011 are the two encodings that
# put the daemon into its high-performance media mode. The viewer adds 1104 (the Mac's cursor shape) at the login.
ENCODINGS = (1103, 1010, 1011)


def encodings():
    return struct.pack(">BBH", 2, 0, len(ENCODINGS)) + b"".join(struct.pack(">i", e) for e in ENCODINGS)


# --- group ---------------------------------------------------------------------------------------------------------
# RFC 3526 section 5: the 4096-bit MODP group's prime, as the 512 octets Apple sends it and our login checks. The
# bytes below are that document's hexadecimal value, and they are byte-identical to the first prime the test Mac
# offered (phone-probe/README.md: the SRP server proof only verifies against this group).
RFC3526_4096 = int((
    "FFFFFFFF FFFFFFFF C90FDAA2 2168C234 C4C6628B 80DC1CD1"
    "29024E08 8A67CC74 020BBEA6 3B139B22 514A0879 8E3404DD"
    "EF9519B3 CD3A431B 302B0A6D F25F1437 4FE1356D 6D51C245"
    "E485B576 625E7EC6 F44C42E9 A637ED6B 0BFF5CB6 F406B7ED"
    "EE386BFB 5A899FA5 AE9F2411 7C4B1FE6 49286651 ECE45B3D"
    "C2007CB8 A163BF05 98DA4836 1C55D39A 69163FA8 FD24CF5F"
    "83655D23 DCA3AD96 1C62F356 208552BB 9ED52907 7096966D"
    "670C354E 4ABC9804 F1746C08 CA18217C 32905E46 2E36CE3B"
    "E39E772C 180E8603 9B2783A2 EC07A28F B5C55DF0 6F4C52C9"
    "DE2BCBF6 95581718 3995497C EA956AE5 15D22618 98FA0510"
    "15728E5A 8AAAC42D AD33170D 04507A33 A85521AB DF1CBA64"
    "ECFB8504 58DBEF0A 8AEA7157 5D060C7D B3970F85 A6E1E4C7"
    "ABF5AE8C DB0933D7 1E8C94E0 4A25619D CEE3D226 1AD2EE6B"
    "F12FFA06 D98A0864 D8760273 3EC86A64 521F2B18 177B200C"
    "BBE11757 7A615D6C 770988C0 BAD946E2 08E24FA0 74E5AB31"
    "43DB5BFC E0FD108E 4B82D120 A9210801 1A723C12 A787E6D7"
    "88719A10 BDBA5B26 99C32718 6AF4E23C 1A946834 B6150BDA"
    "2583E9CA 2AD44CE8 DBBBC2DB 04DE8EF9 2E8EFC14 1FBECAA6"
    "287C5947 4E6BC05D 99B2964F A090C3A2 233BA186 515BE7ED"
    "1F612970 CEE2D7AF B81BDD76 2170481C D0069127 D5B05AA9"
    "93B4EA98 8D8FDDC1 86FFB7DC 90A6C08F 4DF435C9 34063199"
    "FFFFFFFF FFFFFFFF"
).replace(" ", ""), 16)


def group():
    assert RFC3526_4096.bit_length() == 4096
    prime = RFC3526_4096.to_bytes(512, "big")
    assert prime[0] == 0xff and prime[-1] == 0xff
    return prime


# --- media profile -------------------------------------------------------------------------------------------------
# MediaOffer.java encodes this into the 0x1c media configuration. A codec bank carries the payload type the Mac must
# use, its format records, the encoder's feature list and an image description: 1 means the access units come with an
# avcC description, 14 means the HEVC parameter sets travel in band, which is what HevcPicture reads.
#
# This is the field set the M4 negotiated, not a minimal one. beta.43 trimmed it by inference (one format record, one
# transport mode, no feature list, and the negotiator's name changed) and the Mac accepted the session and sent no
# media at all - not one packet on either UDP port: its negotiator builds the answer from this blob and had nothing to
# build. Anything here that looks redundant is a field some measured session carried.
MEDIA_PROFILE = {
    # The negotiator version a viewer reports (field 6). The M4's sessions record exactly this string.
    "negotiator": "Viceroy 1.7.0",
    # The rate the Mac's negotiator derives for a screen-sharing offer of this shape (txMaxBitrate 60000000 in
    # rev/NOTES.md). The Mac owns the bitrate: nothing here sends it, and the OFFER line prints it as the expectation.
    "bitrate": 60000000,
    "video": {
        "tiles": 1,                      # one tile: what the daemon's encoder logged for the native client too
        # Two format records per bank, and four in the H.264 one: the Mac's own 1080p offer repeats them (a 4:2:0 and
        # its 4:4:4 sibling), and the daemon reads the list, not one entry of it.
        "h264": {"mode": 7, "payload": 123, "formats": [1, 2, 1, 2], "formatField3": 50115, "description": 1,
                 "field8": 255,
                 "features": "FLS;MS:-1;LF:-1;LTR;CABAC;POS:0;EOD:1;HTS:2;RR:3;SW:4;AR:8/5,5/8;XR:8/5,5/8;"},
        "hevc": {"mode": 7, "payload": 100, "formats": [1, 2], "formatField3": 50115, "description": 14,
                 "field8": 1,
                 "features": "FLS;LF:-1;POS:5;EOD:1;HTS:2;RR:3;POSE:4;AR:16/9,5/8;XR:16/9,5/8;"},
    },
    # Field 9: the transport modes the Mac may encode for, each (flag, max bit/s, min bit/s) as the port has read them
    # since (the maximum is the one with a measured echo: the 60000000 the Mac derives is the wired-screen entry), in
    # the order the M4's sessions declared them per direction. The negotiator picks its mode from this list and the
    # daemon logs the result as videoconfig txMaxBitrate.
    "tiers": {
        "video": [[4074, 0, 16384], [0, 75000000, 524288], [0, 20000000, 98304], [1, 299], [0, 40000000, 12288],
                  [0, 60000000, 262144], [16, 4100], [4, 6500], [0, 100000000, 1048576], [0, 6000000, 131072]],
        "audio": [[4074, 0, 16384], [0, 75000000, 524288], [0, 20000000, 98304], [0, 40000000, 12288],
                  [0, 60000000, 262144], [1, 299], [0, 100000000, 1048576], [16, 4100], [0, 6000000, 131072],
                  [4, 6500]],
    },
    "audio": {
        "mode": 8,                        # the audio half of the negotiation (the video half is mode 7)
        "field4": 7807,
    },
}


def resources():
    return {
        "viewer": viewer(),
        "display": display(),
        "encodings": encodings(),
        "group": group(),
        "media-profile.json": profile_json(),
    }


def profile_json():
    """The profile as JSON, with a numeric array on one line: a transport mode is one value, and ten of them expanded
    to four lines each is a file nobody reads."""
    text = json.dumps(MEDIA_PROFILE, indent=2, ensure_ascii=False)
    text = re.sub(r"\[\s*(\d[\d,\s]*)\]", lambda m: "[" + ", ".join(p.strip() for p in m.group(1).split(",")) + "]", text)
    return (text + "\n").encode()


def main(argv):
    check = "--check" in argv
    missing = []
    for name, data in resources().items():
        path = ASSETS / name
        if check:
            if not path.exists() or path.read_bytes() != data:
                missing.append(name)
        else:
            path.write_bytes(data)
    if check:
        if missing:
            print("out of date, run tools/screenshare/capabilities.py: " + " ".join(missing))
            return 1
        print("capabilities: " + " ".join(sorted(resources())) + " match the generator")
        return 0
    print("wrote " + " ".join(sorted(resources())) + " to " + str(ASSETS))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
