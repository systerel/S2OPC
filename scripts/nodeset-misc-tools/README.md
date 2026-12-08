Specific tools to adapt third-party NodeSet2 XML files before loading them in S2OPC.

- `fix_bytestrings.py input.xml output.xml`: to be used when the S2OPC XML loader rejects a NodeSet2 because of ByteString values.
  It removes whitespace inside base64 ByteStrings, and drops empty ByteString values and those exceeding 65535 characters (`SOPC_DEFAULT_MAX_STRING_LENGTH`).
