import json
import socket
import threading
import unittest

from atk_player import AtkPlayer, AtkCommandError, AtkProtocolError, AtkTimeoutError


class StubServer:
    def __init__(self, responder):
        self.responder = responder
        self.socket = socket.socket()
        self.socket.bind(("127.0.0.1", 0))
        self.socket.listen(1)
        self.port = self.socket.getsockname()[1]
        self.thread = threading.Thread(target=self.run, daemon=True)

    def __enter__(self): self.thread.start(); return self
    def __exit__(self, *_): self.socket.close(); self.thread.join(1)

    def run(self):
        connection, _ = self.socket.accept()
        with connection:
            stream = connection.makefile("rb")
            for line in stream:
                request = json.loads(line.decode("utf-8"))
                response = self.responder(request)
                connection.sendall(json.dumps(response).encode("utf-8") + b"\n")


class ClientTests(unittest.TestCase):
    def test_sequential_unicode_and_command_error(self):
        def reply(request):
            if request["command"] == "add_bookmark":
                self.assertEqual(request["params"]["note"], "Épaulement")
                return {"id": request["id"], "ok": False, "error": "refused"}
            return {"id": request["id"], "ok": True, "result": {"state": "ready"}}
        with StubServer(reply) as server, AtkPlayer(port=server.port) as player:
            self.assertEqual(player.status()["state"], "ready")
            with self.assertRaises(AtkCommandError):
                player.add_bookmark(note="Épaulement")

    def test_mismatched_id_is_protocol_error(self):
        with StubServer(lambda request: {"id": request["id"] + 1, "ok": True, "result": {}}) as server:
            with AtkPlayer(port=server.port) as player:
                with self.assertRaises(AtkProtocolError): player.status()

    def test_wait_until_frame_uses_authoritative_zero_based_status(self):
        frames = iter((9, 9, 10))
        def reply(request):
            self.assertEqual(request["command"], "get_status")
            frame = next(frames)
            return {"id": request["id"], "ok": True,
                    "result": {"currentFrame": frame, "displayFrame": frame + 1}}
        with StubServer(reply) as server, AtkPlayer(port=server.port) as player:
            status = player.wait_until_frame(10, timeout=1.0, poll_interval=0.001)
            self.assertEqual(status["currentFrame"], 10)
            self.assertEqual(status["displayFrame"], 11)

    def test_wait_until_frame_times_out(self):
        def reply(request):
            return {"id": request["id"], "ok": True,
                    "result": {"currentFrame": 0, "displayFrame": 1}}
        with StubServer(reply) as server, AtkPlayer(port=server.port) as player:
            with self.assertRaises(AtkTimeoutError):
                player.wait_until_frame(1, timeout=0.02, poll_interval=0.001)

    def test_image_export_payloads_are_zero_based(self):
        requests = []
        def reply(request):
            requests.append(request)
            return {"id": request["id"], "ok": True, "result": {"jobId": "job"}}
        with StubServer(reply) as server, AtkPlayer(port=server.port) as player:
            player.export_frame("frame.png", frame=50, overwrite=True)
            player.export_image_sequence("sequence", prefix="shot", start_frame=20, end_frame=40)
        self.assertEqual(requests[0]["command"], "export_frame")
        self.assertEqual(requests[0]["params"]["frame"], 50)
        self.assertTrue(requests[0]["params"]["overwrite"])
        self.assertEqual(requests[1]["command"], "export_image_sequence")
        self.assertEqual(requests[1]["params"]["startFrame"], 20)
        self.assertEqual(requests[1]["params"]["endFrame"], 40)
        self.assertEqual(requests[1]["params"]["prefix"], "shot")

        self.assertNotIn("format", requests[1]["params"])
        for request in requests:
            self.assertNotIn("jpegQuality", request["params"])

    def test_jpeg_frame_and_sequence_options(self):
        requests = []
        def reply(request):
            requests.append(request)
            return {"id": request["id"], "ok": True, "result": {"jobId": "job"}}
        with StubServer(reply) as server, AtkPlayer(port=server.port) as player:
            player.export_frame("cut.jpeg", jpeg_quality=82)
            player.export_image_sequence("sequence", image_format="jpg", jpeg_quality=75)
        self.assertTrue(requests[0]["params"]["path"].endswith("cut.jpeg"))
        self.assertEqual(requests[0]["params"]["jpegQuality"], 82)
        self.assertEqual(requests[1]["params"]["format"], "jpg")
        self.assertEqual(requests[1]["params"]["jpegQuality"], 75)

    def test_image_sequence_requires_both_range_bounds(self):
        with self.assertRaises(ValueError):
            AtkPlayer().export_image_sequence("sequence", start_frame=20)

    def test_export_burn_ins_are_additive_and_legacy_payloads_stay_clean(self):
        requests = []
        def reply(request):
            requests.append(request)
            return {"id": request["id"], "ok": True, "result": {"jobId": "job"}}
        with StubServer(reply) as server, AtkPlayer(port=server.port) as player:
            player.export_review("clean.mp4")
            player.export_frame("frame.png", frame=50, frame_number=True)
            player.export_image_sequence("sequence", bookmark_labels=True, bookmark_notes=True)
        self.assertNotIn("burnIns", requests[0]["params"])
        self.assertEqual(requests[1]["params"]["burnIns"], {
            "frameNumber": True, "bookmarkLabels": False, "bookmarkNotes": False})
        self.assertEqual(requests[2]["params"]["burnIns"], {
            "frameNumber": False, "bookmarkLabels": True, "bookmarkNotes": True})


if __name__ == "__main__": unittest.main()
