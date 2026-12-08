#!/usr/bin/env python3
# -*- coding: utf-8 -*-

# Licensed to Systerel under one or more contributor license
# agreements. See the NOTICE file distributed with this work
# for additional information regarding copyright ownership.
# Systerel licenses this file to you under the Apache
# License, Version 2.0 (the "License"); you may not use this
# file except in compliance with the License. You may obtain
# a copy of the License at
#
#   http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing,
# software distributed under the License is distributed on an
# "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
# KIND, either express or implied.  See the License for the
# specific language governing permissions and limitations
# under the License.

"""Post-processing of a NodeSet2 model:
 - removes the whitespace (indentation, line breaks) in ByteString values (base64),
 - removes the <Value> of ByteStrings whose base64 content exceeds 65535 characters
   (SOPC_DEFAULT_MAX_STRING_LENGTH limit of the loader), e.g. i=7617 / i=8252 of NS0,
 - removes the <Value> of empty ByteStrings.
Usage: fix_bytestrings.py input.xml output.xml
"""
import re, sys

MAX_LEN = 65535
src, dst = sys.argv[1], sys.argv[2]
text = open(src, encoding='utf-8-sig').read()

# Non self-closing opening tag: any attributes, but no '/' just before '>'
OPEN = r'<(?:\w+:)?ByteString\b[^>]*(?<!/)>'
CLOSE = r'</(?:\w+:)?ByteString>'
SELF_CLOSED = r'<(?:\w+:)?ByteString\b[^>]*/>'

BSTR = re.compile(r'(' + OPEN + r')(.*?)(' + CLOSE + r')', re.S)
VALUE = re.compile(r'\s*<Value>\s*(?:' + SELF_CLOSED + r'|' + OPEN + r'(.*?)' + CLOSE + r')\s*</Value>', re.S)

def node_id(pos):
    return re.findall(r'\sNodeId="([^"]+)"', text[:pos])[-1]

removed_big, removed_empty = [], []
def drop(m):
    content = re.sub(r'\s', '', m.group(1) or '')
    if len(content) > MAX_LEN:
        removed_big.append(node_id(m.start()))
        return ''
    if len(content) == 0:
        removed_empty.append(node_id(m.start()))
        return ''
    return m.group(0)
text = VALUE.sub(drop, text)

count = 0
def compact(m):
    global count
    s = re.sub(r'\s', '', m.group(2))
    if s != m.group(2):
        count += 1
    return m.group(1) + s + m.group(3)
text = BSTR.sub(compact, text)

open(dst, 'w', encoding='utf-8').write(text)
print(f"Values removed (> {MAX_LEN} chars): {removed_big}")
print(f"Empty ByteString values removed: {removed_empty}")
print(f"ByteStrings compacted: {count}")
