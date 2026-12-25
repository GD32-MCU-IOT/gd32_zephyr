#!/usr/bin/env python3
# Copyright (c) 2026 GigaDevice Semiconductor Inc.
# SPDX-License-Identifier: Apache-2.0
"""Sign a GD32VW55x Zephyr image for ROM secure boot with the vendor imgtool.

The image is signed as the MBL image and merged with the ROM sys_setting; the
output is programmed at the flash base.

Zephyr already reserves the header gap (CONFIG_ROM_START_OFFSET), but the
vendor imgtool always prepends its own RE_VTOR_ALIGNMENT gap, so the gap is
stripped here before signing.
"""

import argparse
import os
import subprocess
import sys
import tempfile
from pathlib import Path

PASSWORD_ENV = 'GD32_MBL_SIGN_PASSWORD'


def main():
    parser = argparse.ArgumentParser(description=__doc__, allow_abbrev=False)
    parser.add_argument('--imgtool', required=True)
    parser.add_argument('--sysset', required=True)
    parser.add_argument('--gentool', required=True)
    parser.add_argument('--config', required=True)
    parser.add_argument('--header-size', required=True, type=lambda s: int(s, 0))
    parser.add_argument('--algo', required=True, choices=['ECDSA256', 'ED25519'])
    parser.add_argument('--key', required=True)
    parser.add_argument('--cert')
    parser.add_argument('--cert-key')
    parser.add_argument('--default-password')
    parser.add_argument('infile')
    parser.add_argument('outfile')
    args = parser.parse_args()

    data = Path(args.infile).read_bytes()
    gap = data[: args.header_size]
    if len(gap) != args.header_size or any(gap):
        sys.exit(
            f'{args.infile}: first {args.header_size:#x} bytes are not an empty '
            'header gap, check CONFIG_ROM_START_OFFSET'
        )
    body = data[args.header_size :]

    cmd = [
        sys.executable,
        args.imgtool,
        'sign',
        '--config',
        args.config,
        '-t',
        'MBL',
        '-k',
        args.key,
        '--algo_hash',
        'SHA256',
        '--algo_sig',
        args.algo,
    ]
    password = os.environ.get(PASSWORD_ENV) or args.default_password
    if password:
        cmd += ['-P', password]
    if args.cert:
        cmd += ['--cert', args.cert, '--cert_key', args.cert_key]

    with tempfile.TemporaryDirectory() as tmp:
        body_file = Path(tmp) / 'body.bin'
        body_file.write_bytes(body)
        signed_file = Path(tmp) / 'signed.bin'
        subprocess.run(cmd + [str(body_file), str(signed_file)], check=True)

        signed = signed_file.read_bytes()
        if signed[args.header_size : args.header_size + len(body)] != body:
            sys.exit(
                f'{signed_file}: image body is not at offset {args.header_size:#x}, '
                'RE_VTOR_ALIGNMENT and CONFIG_ROM_START_OFFSET disagree'
            )

        sysset_file = Path(tmp) / 'sysset.bin'
        subprocess.run(
            [sys.executable, args.sysset, '-t', 'SYS_SET', '-c', args.config, str(sysset_file)],
            check=True,
        )
        subprocess.run(
            [
                sys.executable,
                args.gentool,
                '--config',
                args.config,
                '--sys_set',
                str(sysset_file),
                '--mbl',
                str(signed_file),
                '-o',
                args.outfile,
            ],
            check=True,
        )


if __name__ == '__main__':
    main()
