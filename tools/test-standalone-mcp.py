#!/usr/bin/env python3
"""Compile the production MCP core against ESP-IDF's pinned cJSON."""
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent


def production_body(source):
    production = (ROOT / f"firmware/main/{source}.c").read_text()
    return "\n".join(line for line in production.splitlines() if not line.startswith("#include"))


def native_source(temporary, source, fixture, marker):
    production = production_body(source)
    template = (ROOT / f"firmware/sim/{fixture}.c").read_text()
    target = Path(temporary) / f"{fixture}.c"
    target.write_text(template.replace(marker, production))
    return str(target)


def main():
    idf = Path(os.environ.get("IDF_PATH", "."))
    json = Path(os.environ.get("CJSON_DIR", idf / "components/json/cJSON"))
    with tempfile.TemporaryDirectory(prefix="kubik-mcp-") as temporary:
        exe = str(Path(temporary) / "mcp-test")
        flags = [os.environ.get("CC", "cc"), "-std=c11", "-O1", "-g", "-Wall", "-Wextra", "-Werror",
                 "-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-fno-pie", "-no-pie",
                 "-Ifirmware/main", f"-I{json}"]
        sources = ["firmware/sim/mcp_rpc_test.c", "firmware/main/mcp_json.c", "firmware/main/mcp_rpc.c",
                   "firmware/main/mcp_tools.c", "firmware/main/mcp_http.c", str(json / "cJSON.c")]
        subprocess.run([*flags, *sources, "-lm", "-o", exe], cwd=ROOT, check=True)
        subprocess.run([exe], cwd=ROOT, check=True)
        http_exe = str(Path(temporary) / "mcp-http-test")
        sources[0] = native_source(temporary, "standalone_mcp", "mcp_http_test", "/* PRODUCTION_STANDALONE_MCP */")
        subprocess.run([*flags, *sources, "-lm", "-o", http_exe], cwd=ROOT, check=True)
        subprocess.run([http_exe], cwd=ROOT, check=True)
        if os.environ.get("MCP_SDK_DIR"):
            subprocess.run(["python3", "tools/test-mcp-sdk.py", http_exe], cwd=ROOT, check=True)
        agent = native_source(temporary, "agent_io", "agent_io_test", "/* PRODUCTION_AGENT_IO */")
        agent_exe = str(Path(temporary) / "agent-test")
        subprocess.run([*flags, agent, str(json / "cJSON.c"), "-lm", "-o", agent_exe], cwd=ROOT, check=True)
        subprocess.run([agent_exe], cwd=ROOT, check=True)
        sd = native_source(temporary, "storage_sd", "storage_test", "/* PRODUCTION_STORAGE */")
        Path(sd).write_text(Path(sd).read_text().replace("/* PRODUCTION_VOICE */", production_body("voice_http")))
        sd_exe = str(Path(temporary) / "sd-test")
        subprocess.run([*flags, "-Ifirmware/sim", sd, "firmware/main/ima_adpcm.c", "firmware/main/mcp_json.c", str(json / "cJSON.c"), "-lm", "-o", sd_exe], cwd=ROOT, check=True)
        subprocess.run([sd_exe], cwd=temporary, check=True)
        voice = native_source(temporary, "voice_config", "voice_config_test", "/* PRODUCTION_VOICE_CONFIG */")
        voice_exe = str(Path(temporary) / "voice-config-test")
        subprocess.run([*flags, voice, str(json / "cJSON.c"), "-lm", "-o", voice_exe], cwd=ROOT, check=True)
        subprocess.run([voice_exe], cwd=ROOT, check=True)
        local = native_source(temporary, "voice_local", "voice_local_test", "/* PRODUCTION_VOICE_LOCAL */")
        local_exe = str(Path(temporary) / "voice-local-test")
        subprocess.run([*flags, local, "firmware/main/ima_adpcm.c", str(json / "cJSON.c"), "-lm", "-o", local_exe], cwd=ROOT, check=True)
        subprocess.run([local_exe], cwd=ROOT, check=True)
        scheduler = native_source(temporary, "mascot_api", "mascot_api_test", "/* PRODUCTION_MASCOT_API */")
        scheduler_exe = str(Path(temporary) / "mascot-api-test")
        subprocess.run([*flags, scheduler, str(json / "cJSON.c"), "-lm", "-o", scheduler_exe], cwd=ROOT, check=True)
        subprocess.run([scheduler_exe], cwd=ROOT, check=True)


if __name__ == "__main__":
    main()
