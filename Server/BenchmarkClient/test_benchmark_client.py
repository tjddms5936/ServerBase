"""로컬 TCP 대역으로 부하 클라이언트의 패킷과 측정 집계를 검증한다."""

from contextlib import contextmanager
import json
from pathlib import Path
import socket
import socketserver
import struct
import subprocess
import sys
import tempfile
import threading
import time


RESPONSE_TEXT = b"Hello my world"
# 서버와 같은 와이어 형식을 테스트 코드에서 독립적으로 조립해 실제 수신 내용과 비교한다.
RESPONSE = struct.pack("!IIH", 1, 10 + len(RESPONSE_TEXT), len(RESPONSE_TEXT)) + RESPONSE_TEXT


def receive_exact(sock, size):
    """TCP 스트림에서 지정한 바이트 수만큼 모으고, 먼저 닫히면 None을 반환한다."""
    data = bytearray()
    while len(data) < size:
        chunk = sock.recv(size - len(data))
        if not chunk:
            return None
        data.extend(chunk)
    return bytes(data)


@contextmanager
def peer(behavior, message_bytes):
    """임시 로컬 포트에서 지정한 응답 동작을 재현하는 TCP 대역을 띄운다."""

    class Handler(socketserver.BaseRequestHandler):
        def handle(self):
            """받은 채팅 요청의 유효성을 확인하고 시나리오에 맞는 응답을 보낸다."""
            self.request.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            try:
                # 8바이트 헤더와 나머지 본문을 분리해 읽고, 패킷 ID·길이·데이터를 확인한다.
                while header := receive_exact(self.request, 8):
                    packet_id, frame_size = struct.unpack("!II", header)
                    assert (packet_id, frame_size) == (0, 14 + message_bytes)
                    body = receive_exact(self.request, frame_size - 8)
                    assert body == struct.pack("!H", message_bytes) + b"x" * message_bytes + b"\0" * 4
                    if behavior == "disconnect":
                        return
                    if behavior == "timeout":
                        time.sleep(0.4)
                        return
                    if behavior == "invalid":
                        self.request.sendall(RESPONSE[:-1] + b"!")
                        return
                    if behavior == "drain":
                        # 측정 창 종료 뒤, 요청 제한 시간 안에 정상 응답이 도착하게 한다.
                        time.sleep(1.1)
                        self.request.sendall(RESPONSE)
                        return
                    # 한 응답을 두 번에 나눠 보내고, 두 조각 사이에 짧은 간격을 둔다.
                    self.request.sendall(RESPONSE[:3])
                    time.sleep(0.005)
                    self.request.sendall(RESPONSE[3:])
            except (BrokenPipeError, ConnectionResetError):
                return

    with socketserver.ThreadingTCPServer(("127.0.0.1", 0), Handler) as server:
        server.daemon_threads = True
        thread = threading.Thread(target=server.serve_forever, kwargs={"poll_interval": 0.05})
        thread.start()
        try:
            yield server.server_address[1]
        finally:
            server.shutdown()
            thread.join()


def run(executable, port, *, connections=1, message_bytes=64, warmup=0, timeout=2000, output=None, rate=None):
    """지정한 조건으로 부하 실행 파일을 호출하고 종료 코드와 표준 출력을 가져온다."""
    command = [executable, "--port", str(port), "--connections", str(connections),
               "--message-bytes", str(message_bytes), "--warmup-seconds", str(warmup),
               "--duration-seconds", "1", "--timeout-ms", str(timeout)]
    if rate is not None:
        command.extend(("--mode", "open-loop", "--rate", str(rate)))
    if output is not None:
        command.extend(("--output", str(output)))
    return subprocess.run(command, capture_output=True, text=True, encoding="utf-8", timeout=12)


def check_counts(stats):
    """응답, 실패, 미완료 건수와 지연 표본 수가 집계 규칙에 맞는지 확인한다."""
    assert stats["unfinished_requests"] == 0, stats
    assert stats["failed_requests"] == sum(stats[field] for field in
        ("timeouts", "disconnected", "io_errors", "invalid_responses")), stats
    assert stats["requests_started"] == stats["valid_responses"] + stats["failed_requests"], stats
    assert stats["valid_responses"] == stats["valid_responses_in_window"] + stats["valid_responses_after_window"], stats
    assert stats["latency_ms"]["samples"] == stats["valid_responses"], stats


def check_open_counts(stats, scheduled):
    """발송 시각과 발송 시도·접수·누락이 중복 없이 집계됐는지 확인한다."""
    check_counts(stats)
    assert stats["requests_scheduled"] == scheduled, stats
    assert stats["requests_scheduled"] == stats["requests_started"] + stats["missed_requests"], stats
    assert stats["missed_requests"] == stats["missed_no_idle_connection"] + stats["missed_schedule"], stats
    assert stats["valid_responses"] <= stats["requests_submitted"] <= stats["requests_started"], stats


def check_open_loop(executable):
    """전체 목표 요청률, 구간 분리, 빈 연결 부족과 발송 누락을 검증한다."""
    # 요청률 9를 워커 2개가 나눠도 워밍업·측정 각각 정확히 9번만 발송한다.
    with peer("normal", 64) as port:
        result = run(executable, port, connections=4, warmup=1, rate=9)
        assert result.returncode == 0, result
        report = json.loads(result.stdout)
        assert report["config"]["mode"] == "open-loop" and report["config"]["rate"] == 9, report
        for phase in ("warmup", "measurement"):
            stats = report[phase]
            check_open_counts(stats, 9)
            assert stats["requests_submitted"] == stats["requests_submitted_per_sec"] == 9, stats
            assert stats["valid_responses_in_window"] == 9, stats

    # 서버 응답이 측정 종료 뒤에 오면 한 연결은 첫 요청만 처리할 수 있다.
    with peer("drain", 64) as port:
        result = run(executable, port, rate=10)
        assert result.returncode == 2, result
        report = json.loads(result.stdout)
        check_open_counts(report["warmup"], 0)
        stats = report["measurement"]
        check_open_counts(stats, 10)
        assert stats["requests_submitted"] == stats["valid_responses_after_window"] == 1, stats
        assert stats["valid_responses_in_window"] == 0, stats
        assert stats["missed_no_idle_connection"] == 9, stats

    # 실패로 소켓이 모두 닫히면 이후 예약 시각도 누락으로 집계한다.
    with peer("invalid", 64) as port:
        result = run(executable, port, rate=5)
        assert result.returncode == 2, result
        stats = json.loads(result.stdout)["measurement"]
        check_open_counts(stats, 5)
        assert stats["requests_submitted"] == stats["invalid_responses"] == 1, stats
        assert stats["missed_no_idle_connection"] == 4, stats

    # 발송 간격을 극단적으로 줄이면 놓친 시간표를 몰아서 전송하지 않고 누락으로 센다.
    with peer("normal", 64) as port:
        result = run(executable, port, rate=1_000_000)
        assert result.returncode == 2, result
        stats = json.loads(result.stdout)["measurement"]
        check_open_counts(stats, 1_000_000)
        assert stats["missed_schedule"] > 0, stats


def main(executable):
    """정상·실패 시나리오를 실행해 요청 분류, 시간 경계와 결과 파일을 검증한다."""
    executable = str(Path(executable).resolve(strict=True))
    # 최대 허용 크기의 요청으로 분할 수신, 다중 연결, 워밍업 분리와 JSON 저장을 함께 확인한다.
    with tempfile.TemporaryDirectory() as directory:
        output = Path(directory) / "측정.json"
        with peer("normal", 8177) as port:
            result = run(executable, port, connections=4, message_bytes=8177, warmup=1, output=output)
            assert result.returncode == 0, result
            report = json.loads(result.stdout)
            assert report == json.loads(output.read_text(encoding="utf-8"))
            assert report["status"] == "ok" and report["connections"]["connected"] == 4, report
            assert report["config"]["mode"] == "closed-loop" and "rate" not in report["config"], report
            assert report["config"]["request_frame_bytes"] == 8191, report
            assert report["config"]["workers"] == 2, report
            for phase in ("warmup", "measurement"):
                stats = report[phase]
                check_counts(stats)
                assert stats["valid_responses_in_window"] > 0, stats
                assert stats["received_bytes"] == stats["valid_responses"] * len(RESPONSE), stats
                assert stats["sent_bytes"] == stats["valid_responses"] * 8191, stats
                assert stats["valid_responses_per_sec"] == stats["valid_responses_in_window"], stats
                assert 0 < stats["latency_ms"]["p50"] <= stats["latency_ms"]["p99"], stats
            # 같은 경로를 다시 지정해도 앞선 JSON 결과를 덮어쓰지 않는지 확인한다.
            repeat = run(executable, port, output=output)
            assert repeat.returncode == 1 and json.loads(output.read_text(encoding="utf-8")) == report

    # 요청 실패 원인별로 해당 카운터만 기록되고 성공 지연 표본이 생기지 않는지 확인한다.
    for behavior, field in (("timeout", "timeouts"), ("invalid", "invalid_responses"), ("disconnect", "disconnected")):
        with peer(behavior, 64) as port:
            result = run(executable, port, timeout=100)
            assert result.returncode == 2, result
            stats = json.loads(result.stdout)["measurement"]
            check_counts(stats)
            assert stats["requests_started"] == 1 and stats[field] == 1, stats
            assert stats["latency_ms"]["p99"] is None, stats

    # 측정 종료 후 회수한 정상 응답은 성공에는 포함되고 초당 응답 수에는 반영되지 않는다.
    with peer("drain", 64) as port:
        result = run(executable, port)
        assert result.returncode == 2, result
        stats = json.loads(result.stdout)["measurement"]
        check_counts(stats)
        assert stats["valid_responses_after_window"] == 1 and stats["valid_responses_per_sec"] == 0, stats

    # 포트를 바인딩한 채 listen하지 않아 다른 서비스가 개입하지 않는 연결 거절 상황을 만든다.
    with socket.socket() as bound_only:
        bound_only.bind(("127.0.0.1", 0))
        result = run(executable, bound_only.getsockname()[1], connections=4)
        assert result.returncode == 2, result
        assert json.loads(result.stdout)["connections"] == {
            "connected": 0, "connect_errors": 4, "connect_timeouts": 0
        }

    bad_size = subprocess.run([executable, "--message-bytes", "8178"], capture_output=True, timeout=5)
    assert bad_size.returncode == 1 and b"0..8177" in bad_size.stderr, bad_size
    for arguments, error in (
        (["--mode", "open-loop"], b"requires --rate"),
        (["--mode", "open-loop", "--rate", "0"], b"1..1000000"),
        (["--rate", "9"], b"requires --mode open-loop"),
    ):
        result = subprocess.run([executable, *arguments], capture_output=True, timeout=5)
        assert result.returncode == 1 and error in result.stderr, result
    check_open_loop(executable)
    print("PASS: closed-loop regression, open-loop pacing, warmup, omissions, connection loss, CLI, and JSON output")


if __name__ == "__main__":
    main(sys.argv[1])
