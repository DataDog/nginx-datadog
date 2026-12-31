import json
import time
from pathlib import Path

from .. import case

# Directories inside the nginx test container.
CAPTURE_ROOT = "/datadog-capture"
RULE_FILE = f"{CAPTURE_ROOT}/rule.json"
OUTPUT_DIR = f"{CAPTURE_ROOT}/output"

# The base nginx configuration for the capture tests. The rule file is
# written (and rewritten) by the tests themselves.
CONF_TEMPLATE = """load_module /datadog-tests/ngx_http_datadog_module.so;

worker_processes 1;

events {{
    worker_connections 1024;
}}

http {{
    datadog_capture_rule_file {rule_file};
    datadog_capture_output_dir {output_dir};

    client_max_body_size 1024;
    large_client_header_buffers 2 1k;

    server {{
        listen 80;
        http2 on;
        server_name localhost;

        location /echo {{
            return 200 "echo";
        }}
    }}
}}
"""

CONF_TEMPLATE_WITHOUT_CAPTURE = CONF_TEMPLATE.replace(
    "    datadog_capture_rule_file {rule_file};\n"
    "    datadog_capture_output_dir {output_dir};\n",
    "",
)

RULE_TEMPLATE = '{"rule_id":"capture-test","path_prefix":"/","status_min":0}'

# A header value larger than the 1k `large_client_header_buffers` size.
OVERSIZED_HEADER_VALUE = "x" * 2048
# A body larger than the 1024 `client_max_body_size`.
OVERSIZED_BODY = "b" * 2048


class TestCapture(case.TestCase):

    requires_capture = True

    def setUp(self):
        super().setUp()
        self.apply_capture_config()

    # -- harness helpers ---------------------------------------------------

    def apply_capture_config(self, rule=RULE_TEMPLATE):
        self.orch.exec_in_nginx(
            f"mkdir -p {OUTPUT_DIR} && rm -f {OUTPUT_DIR}/*.jsonl")
        self.orch.nginx_replace_file(RULE_FILE, rule)
        conf = CONF_TEMPLATE.format(rule_file=RULE_FILE, output_dir=OUTPUT_DIR)
        status, log_lines = self.orch.nginx_replace_config(
            conf, "nginx-capture.conf")
        self.assertEqual(status, 0, log_lines)

    def records(self):
        """Return the capture records written so far, as parsed JSON."""
        output = self.orch.exec_in_nginx(
            f"cat {OUTPUT_DIR}/*.jsonl 2>/dev/null || true")
        return [json.loads(line) for line in output.splitlines() if line]

    def wait_for_records(self, count, timeout_secs=5):
        """Wait until at least `count` records exist; return them all."""
        deadline = time.monotonic() + timeout_secs
        while time.monotonic() < deadline:
            records = self.records()
            if len(records) >= count:
                return records
            time.sleep(0.25)
        return self.records()

    def replace_rule_file(self, rule):
        """Replace the rule file through a new inode, without touching
        nginx."""
        self.orch.exec_in_nginx(f"printf '%s' '{rule}' > {RULE_FILE}.new"
                                f" && mv -f {RULE_FILE}.new {RULE_FILE}")

    # -- HTTP/1.1 ----------------------------------------------------------

    def test_accepted_http1(self):
        status, headers, body = self.orch.send_nginx_http_request(
            "/echo",
            method="POST",
            req_body="hello",
            headers={
                "Authorization": "Bearer secret",
                "X-Capture": "yes"
            },
        )
        self.assertEqual(status, 200)

        records = self.wait_for_records(1)
        self.assertEqual(len(records), 1)
        record = records[0]
        self.assertEqual(record["capture"]["schema"], "poc.v4")
        self.assertEqual(record["http"]["method"], "POST")
        self.assertEqual(record["http"]["url"], "/echo")
        self.assertEqual(record["http"]["status_code"], 200)
        self.assertIsNone(record["capture"]["reason"])
        self.assertIsNone(record["capture"]["h2_stream_id"])
        self.assertEqual(record["request"]["body"], "hello")
        header = self.find_header(record["request"]["headers"],
                                  "authorization")
        self.assertEqual(header["value"], "<masked>")
        self.assertTrue(header["masked"])
        self.assertIsNotNone(
            self.find_header(record["request"]["headers"], "x-capture"))
        # The request was served by nginx itself: no upstream.
        self.assertEqual(record["request"]["body_source"], "body_filter")

    def test_body_too_large_declared_http1(self):
        status, _, _ = self.orch.send_nginx_http_request(
            "/echo", method="POST", req_body=OVERSIZED_BODY)
        self.assertEqual(status, 413)

        records = self.wait_for_records(1)
        self.assertEqual(len(records), 1)
        record = records[0]
        self.assertEqual(record["capture"]["reason"], "body_too_large")
        self.assertEqual(record["capture"]["rejected_by"], "nginx")
        self.assertEqual(record["request"]["body_declared_size"],
                         len(OVERSIZED_BODY))

    def test_body_too_large_streamed_http1(self):
        status, _, _ = self.orch.send_nginx_http_request(
            "/echo",
            method="POST",
            req_body=OVERSIZED_BODY,
            headers={"Transfer-Encoding": "chunked"},
        )
        self.assertEqual(status, 413)

        records = self.wait_for_records(1)
        self.assertEqual(len(records), 1)
        record = records[0]
        self.assertEqual(record["capture"]["reason"], "body_too_large")
        self.assertEqual(record["request"]["body_source"], "body_filter")

    def test_oversized_header_http1(self):
        raw_request = (f"GET /echo HTTP/1.1\r\nHost: localhost\r\n"
                       f"X-Big: {OVERSIZED_HEADER_VALUE}\r\n\r\n")
        self.orch.send_nginx_request_until_close(raw_request)

        records = self.wait_for_records(1)
        self.assertEqual(len(records), 1)
        record = records[0]
        self.assertEqual(record["capture"]["reason"], "header_line_too_large")
        self.assertEqual(record["request"]["breaking_header"]["name"], "X-Big")

    # -- HTTP/2 ------------------------------------------------------------

    def test_accepted_http2(self):
        status, _, _ = self.orch.send_nginx_http_request("/echo",
                                                         method="POST",
                                                         req_body="hello",
                                                         http_version=2)
        self.assertEqual(status, 200)

        records = self.wait_for_records(1)
        self.assertEqual(len(records), 1)
        record = records[0]
        self.assertEqual(record["http"]["version"], "2.0")
        self.assertIsInstance(record["capture"]["h2_stream_id"], int)
        self.assertEqual(record["request"]["body"], "hello")

    def test_body_too_large_declared_http2(self):
        status, _, _ = self.orch.send_nginx_http_request(
            "/echo", method="POST", req_body=OVERSIZED_BODY, http_version=2)
        self.assertEqual(status, 413)

        records = self.wait_for_records(1)
        self.assertEqual(len(records), 1)
        record = records[0]
        self.assertEqual(record["capture"]["reason"], "body_too_large")
        self.assertIsInstance(record["capture"]["h2_stream_id"], int)

    def test_body_too_large_streamed_http2(self):
        status, _, _ = self.orch.send_nginx_http_request(
            "/echo",
            method="POST",
            req_body=OVERSIZED_BODY,
            http_version=2,
            headers={"Transfer-Encoding": "chunked"},
        )
        self.assertEqual(status, 413)

        records = self.wait_for_records(1)
        self.assertEqual(len(records), 1)
        record = records[0]
        self.assertEqual(record["capture"]["reason"], "body_too_large")
        self.assertEqual(record["request"]["body_source"], "body_filter")

    def test_oversized_header_http2(self):
        # A header value over the h2 max field size: the stream is refused
        # while its headers are read.
        status, _, _ = self.orch.send_nginx_http_request(
            "/echo",
            headers={"X-Big": OVERSIZED_HEADER_VALUE},
            http_version=2,
        )
        self.assertIn(status, (0, 400, 431))

        records = self.wait_for_records(1)
        self.assertEqual(len(records), 1)
        record = records[0]
        self.assertEqual(record["http"]["version"], "2.0")
        self.assertEqual(record["capture"]["reason"], "h2_headers_incomplete")
        self.assertEqual(record["capture"]["rejected_by"], "nginx")
        self.assertEqual(record["request"]["breaking_header"]["name"], "X-Big")

    # -- off and hot reload ------------------------------------------------

    def test_directives_omitted(self):
        status, log_lines = self.orch.nginx_replace_config(
            CONF_TEMPLATE_WITHOUT_CAPTURE.format(rule_file=RULE_FILE,
                                                 output_dir=OUTPUT_DIR),
            "nginx-without-capture.conf",
        )
        self.assertEqual(status, 0, log_lines)
        self.orch.exec_in_nginx(f"rm -f {OUTPUT_DIR}/*.jsonl")

        status, _, _ = self.orch.send_nginx_http_request("/echo",
                                                         method="POST",
                                                         req_body="hello")
        self.assertEqual(status, 200)

        time.sleep(1)
        self.assertEqual(self.records(), [])
        for line in self.orch.logs["nginx"].queue:
            self.assertNotIn("datadog capture", line)

    def test_hot_reload(self):
        status, _, _ = self.orch.send_nginx_http_request("/echo",
                                                         method="POST",
                                                         req_body="hello")
        self.assertEqual(status, 200)
        self.assertEqual(len(self.wait_for_records(1)), 1)

        # Capture disabled through a rewritten rule file: no reload, no new
        # records.
        self.replace_rule_file(
            '{"rule_id":"capture-test","enabled":false,"path_prefix":"/"}')
        status, _, _ = self.orch.send_nginx_http_request(
            "/echo", method="POST", req_body="hello-again")
        self.assertEqual(status, 200)
        time.sleep(3)  # the rule file is re-checked at most every 2 seconds
        self.assertEqual(len(self.records()), 1)

        # Re-enabled, now restricted to another path prefix.
        self.replace_rule_file(
            '{"rule_id":"capture-test","path_prefix":"/other"}')
        status, _, _ = self.orch.send_nginx_http_request(
            "/echo", method="POST", req_body="hello-again")
        self.assertEqual(status, 200)
        time.sleep(3)
        self.assertEqual(len(self.records()), 1)

    # -- helpers -----------------------------------------------------------

    @staticmethod
    def find_header(headers, lower_name):
        for header in headers:
            if header["name"].lower() == lower_name:
                return header
        return None
