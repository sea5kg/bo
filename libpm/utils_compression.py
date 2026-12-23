#!/usr/bin/env python3
##################################################################################
#
# bo v0.2.3
#
# ______
# ___  /_______    ____________  _______________
# __  __ \  __ \   __  ___/_  / / /_  __ \  ___/
# _  /_/ / /_/ /   _(__  )_  /_/ /_  / / / /__
# /_.___/\____/    /____/ _\__, / /_/ /_/\___/
#                         /____/
#
# MIT License
#
# Copyright (c) 2025-2026 Evgenii Sopov
#
# Permission is hereby granted, free of charge, to any person obtaining a copy
# of this software and associated documentation files (the "Software"), to deal
# in the Software without restriction, including without limitation the rights
# to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
# copies of the Software, and to permit persons to whom the Software is
# furnished to do so, subject to the following conditions:
#
# The above copyright notice and this permission notice shall be included in all
# copies or substantial portions of the Software.
#
# THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
# IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
# FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
# AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
# LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
# OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
# SOFTWARE.
#
# Original repository: https://github.com/sea5kg/bo
#
##################################################################################

""" Utils Network Files """

import io
import os
import subprocess
import shutil
import zipfile

try:
    from compression import zstd
    HAS_ZSTD = True
except ImportError:  # python older than 3.14
    zstd = None
    HAS_ZSTD = False

try:
    import zstandard
    HAS_ZSTANDARD = True
except ImportError:
    zstandard = None
    HAS_ZSTANDARD = False


class UtilsCompression:
    """ UtilsCompression """

    @staticmethod
    def unpack_zstd(data):
        """ the unpacked bytes of a zstd stream, or None when there is nothing here to do
        it: python 3.14+, the module 'zstandard' or the program 'zstd' is needed """
        if HAS_ZSTD:
            return zstd.decompress(data)
        if HAS_ZSTANDARD:
            return zstandard.ZstdDecompressor().stream_reader(io.BytesIO(data)).read()
        if shutil.which("zstd") is not None:
            return subprocess.run(["zstd", "-d", "-c"], input=data, stdout=subprocess.PIPE, check=False).stdout
        return None

    @staticmethod
    def write_archive(root_dir, package_dir, archive):
        """ the files of the directory as the zip archive in the root of the repository """
        archive_path = os.path.join(root_dir, archive)
        if os.path.exists(archive_path):
            os.remove(archive_path)
        with zipfile.ZipFile(archive_path, "w", zipfile.ZIP_DEFLATED) as zipper:
            for name in sorted(os.listdir(package_dir)):
                zipper.write(os.path.join(package_dir, name), arcname=name)
