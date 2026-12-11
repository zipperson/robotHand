"""Hand tracking -> per-finger curl (0 open .. 100 closed), streamed to the C GUI.

Protocol (TCP, localhost): one line per frame, "C t i m r p\n", ints 0..100.
Nothing is sent when no hand is visible, so the GUI reports NO SIGNAL and holds.
"""
import argparse
import math
import socket
import time

import cv2
import mediapipe as mp

# Landmark triples whose joint angle measures curl. Angle is taken at the middle point.
FINGER_JOINTS = {
    "thumb":  [(1, 2, 3), (2, 3, 4)],
    "index":  [(5, 6, 8)],
    "middle": [(9, 10, 12)],
    "ring":   [(13, 14, 16)],
    "pinky":  [(17, 18, 20)],
}
ORDER = ["thumb", "index", "middle", "ring", "pinky"]
# (angle when open, angle when fully closed) in degrees. Tune for your hand.
ANGLE_RANGE = {
    "thumb":  (160.0, 115.0),
    "index":  (170.0, 70.0),
    "middle": (170.0, 70.0),
    "ring":   (170.0, 70.0),
    "pinky":  (170.0, 70.0),
}


def joint_angle(a, b, c):
    v1 = (a.x - b.x, a.y - b.y, a.z - b.z)
    v2 = (c.x - b.x, c.y - b.y, c.z - b.z)
    dot = sum(p * q for p, q in zip(v1, v2))
    n1 = math.sqrt(sum(p * p for p in v1))
    n2 = math.sqrt(sum(p * p for p in v2))
    if n1 == 0 or n2 == 0:
        return 180.0
    return math.degrees(math.acos(max(-1.0, min(1.0, dot / (n1 * n2)))))


def finger_curl(lm, name):
    angles = [joint_angle(lm[a], lm[b], lm[c]) for a, b, c in FINGER_JOINTS[name]]
    ang = sum(angles) / len(angles)
    open_a, closed_a = ANGLE_RANGE[name]
    return max(0.0, min(1.0, (open_a - ang) / (open_a - closed_a)))


class Link:
    """TCP client that reconnects automatically."""

    def __init__(self, host, port):
        self.addr = (host, port)
        self.sock = None
        self.next_try = 0.0

    def send(self, line):
        if self.sock is None and time.time() >= self.next_try:
            try:
                self.sock = socket.create_connection(self.addr, timeout=0.5)
                self.sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            except OSError:
                self.sock = None
                self.next_try = time.time() + 1.0
        if self.sock is not None:
            try:
                self.sock.sendall(line.encode())
            except OSError:
                self.sock.close()
                self.sock = None
                self.next_try = time.time() + 1.0

    @property
    def connected(self):
        return self.sock is not None


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--camera", type=int, default=0)
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=5005)
    ap.add_argument("--alpha", type=float, default=0.5, help="smoothing 0..1 (higher = faster)")
    ap.add_argument("--no-preview", action="store_true")
    ap.add_argument("--no-mirror", action="store_true", help="do not flip the preview")
    args = ap.parse_args()

    cap = cv2.VideoCapture(args.camera, cv2.CAP_DSHOW)
    if not cap.isOpened():
        raise SystemExit(f"Cannot open camera {args.camera}")

    hands = mp.solutions.hands.Hands(
        max_num_hands=1,
        model_complexity=1,
        min_detection_confidence=0.6,
        min_tracking_confidence=0.5,
    )
    drawer = mp.solutions.drawing_utils
    link = Link(args.host, args.port)
    smooth = None

    try:
        while True:
            ok, frame = cap.read()
            if not ok:
                time.sleep(0.01)
                continue
            rgb = cv2.cvtColor(frame, cv2.COLOR_BGR2RGB)
            res = hands.process(rgb)

            if res.multi_hand_world_landmarks:
                # World landmarks are metric 3D, so curl is robust to hand rotation.
                world = res.multi_hand_world_landmarks[0].landmark
                raw = [finger_curl(world, n) for n in ORDER]
                smooth = raw if smooth is None else [
                    args.alpha * r + (1 - args.alpha) * s for r, s in zip(raw, smooth)
                ]
                link.send("C " + " ".join(str(round(c * 100)) for c in smooth) + "\n")
                if not args.no_preview:
                    drawer.draw_landmarks(
                        frame, res.multi_hand_landmarks[0], mp.solutions.hands.HAND_CONNECTIONS
                    )
            else:
                smooth = None  # re-seed smoothing when the hand returns

            if not args.no_preview:
                view = frame if args.no_mirror else cv2.flip(frame, 1)
                status = "GUI connected" if link.connected else "GUI not connected"
                cv2.putText(view, status, (10, 25), cv2.FONT_HERSHEY_SIMPLEX, 0.7, (0, 255, 0), 2)
                if smooth:
                    txt = " ".join(f"{n[0].upper()}{round(c * 100):3d}" for n, c in zip(ORDER, smooth))
                    cv2.putText(view, txt, (10, 55), cv2.FONT_HERSHEY_SIMPLEX, 0.6, (255, 255, 0), 2)
                cv2.imshow("hand_vision (ESC to quit)", view)
                if cv2.waitKey(1) & 0xFF == 27:
                    break
    except KeyboardInterrupt:
        pass
    finally:
        cap.release()
        hands.close()
        cv2.destroyAllWindows()


if __name__ == "__main__":
    main()
