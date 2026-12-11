#!/usr/bin/env python3
"""Compile the production MCP core against ESP-IDF's pinned cJSON."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent


def main():
    idf = Path(os.environ["IDF_PATH"])
    json = idf / "components/json/cJSON"
    with tempfile.TemporaryDirectory(prefix="kubik-mcp-") as temporary:
        exe = str(Path(temporary) / "mcp-test")
        flags = [os.environ.get("CC", "cc"), "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                 "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-fno-pie", "-no-pie",
                 "-Ifirmware/main", f"-I{json}"]
        sources = ["firmware/sim/mcp_rpc_test.c", "firmware/main/mcp_json.c", "firmware/main/mcp_rpc.c",
                   "firmware/main/mcp_tools.c", "firmware/main/mcp_http.c", str(json / "cJSON.c")]
        subprocess.run([*flags, *sources, "-lm", "-o", exe], cwd=ROOT, check=True)
        subprocess.run([exe], cwd=ROOT, check=True)


if __name__ == "__main__":
    main()
