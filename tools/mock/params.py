# SPDX-FileCopyrightText: 2026 Lars Greiss / LG Aquatic Life
# SPDX-License-Identifier: GPL-3.0-or-later

# Query parameters as the firmware reads them (lgal/http.h: optional_int, optional_decimal and
# optional_word): one that is not given returns the default; a malformed one or one out of range is
# refused. webui_server.py answers Invalid with 400 invalid_param.
from urllib.parse import parse_qsl, urlsplit

REQUIRED = object()  # as the default: the parameter must be given


class Invalid(Exception):
    """What is allowed ("tier=0..2"): the message of the answer"""


def query(url):
    """Parameters of an address; "name=" is given, but empty, as on the device"""
    return dict(parse_qsl(urlsplit(url).query, keep_blank_values=True))


def _number(kind, q, key, lo, hi, default):
    if key not in q:
        if default is REQUIRED: raise Invalid(key + " required")
        return default
    try: v = kind(q[key])
    except ValueError: v = None
    if v is None or not lo <= v <= hi: raise Invalid(f"{key}={lo:.10g}..{hi:.10g}")
    return v


def whole(q, key, lo, hi, default=None): return _number(int, q, key, lo, hi, default)


def decimal(q, key, lo, hi, default=None): return _number(float, q, key, lo, hi, default)


def word(q, key, words, default=None):
    if key not in q: return default
    if q[key] not in words: raise Invalid(key + "=" + "|".join(words))
    return q[key]
