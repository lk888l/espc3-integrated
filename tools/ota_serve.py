"""Serve only a GameBox release manifest and its signed image over TLS for acceptance tests."""
import argparse
import json
import shutil
import ssl
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from ota_release import manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--release", type=Path, required=True)
    parser.add_argument("--cert", type=Path, required=True, help="server PEM including the intermediate chain")
    parser.add_argument("--key", type=Path, required=True, help="TLS server private key")
    parser.add_argument("--bind", default="127.0.0.1")
    parser.add_argument("--port", type=int, default=8443)
    parser.add_argument("--test-only", action="store_true", help="permit an explicitly marked rollback-test image")
    args = parser.parse_args()
    metadata = json.loads((args.release / "manifest.json").read_text(encoding="utf-8"))
    expected = manifest((args.release / "firmware.bin").read_bytes(), metadata["url"])
    if args.test_only and metadata.get("test_only") is True:
        expected["test_only"] = True
    if metadata != expected:
        parser.error("release manifest and image do not match")

    class ReleaseHandler(BaseHTTPRequestHandler):
        def do_GET(self):
            files = {"/manifest.json": "application/json", "/firmware.bin": "application/octet-stream"}
            if self.path not in files:
                self.send_error(404)
                return
            path = args.release / self.path[1:]
            with path.open("rb") as stream:
                self.send_response(200)
                self.send_header("Content-Type", files[self.path])
                self.send_header("Content-Length", str(path.stat().st_size))
                self.end_headers()
                shutil.copyfileobj(stream, self.wfile)

    tls = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    tls.minimum_version = ssl.TLSVersion.TLSv1_2
    tls.load_cert_chain(args.cert, args.key)
    with ThreadingHTTPServer((args.bind, args.port), ReleaseHandler) as server:
        server.socket = tls.wrap_socket(server.socket, server_side=True)
        print(f"Serving /manifest.json and /firmware.bin on https://{args.bind}:{args.port}", flush=True)
        server.serve_forever()


if __name__ == "__main__":
    main()
