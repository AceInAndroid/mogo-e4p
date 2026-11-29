#!/usr/bin/env python3
"""生成公开的固件主题镜像配置。/ Generate public Kconfig defaults for the signed theme mirror."""
import argparse
import ipaddress
import os
from pathlib import Path
import re


def render(ip, port, public):
    if not any((ip, port, public)):
        return ""
    address = ipaddress.IPv4Address(ip)
    if not public or not re.fullmatch(r"04[0-9a-f]{128}", public):
        raise ValueError("expected uncompressed 65-byte P-256 public key (lowercase hex)")
    from cryptography.hazmat.primitives.asymmetric import ec
    ec.EllipticCurvePublicKey.from_encoded_point(ec.SECP256R1(), bytes.fromhex(public))
    port = int(port or 8080)
    if not 1 <= port <= 65535:
        raise ValueError("invalid mirror port")
    return (f'CONFIG_MOGO_THEME_MIRROR_IPV4="{address}"\n'
            f'CONFIG_MOGO_THEME_MIRROR_PORT={port}\n'
            f'CONFIG_MOGO_THEME_SIGNER_HEX="{public}"\n')


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    result = render(*(os.getenv("MOGO_THEME_" + name, "") for name in
                      ("MIRROR_IPV4", "MIRROR_PORT", "SIGNER_HEX")))
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(result, encoding="ascii")
