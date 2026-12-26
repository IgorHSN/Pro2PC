"""Confere o app por fora: lê o Xbox virtual pela XInput do Windows e o giroscópio por UDP.

Não usa nenhum código do app. Uso: py tests/cliente_independente.py CAMINHO_DO_pro2pc-cli.exe
"""
import ctypes, os, socket, struct, subprocess, sys, time, zlib

PORT = 26791
xinput = ctypes.WinDLL("xinput1_4")


class State(ctypes.Structure):
    _fields_ = [("packet", ctypes.c_uint32), ("buttons", ctypes.c_uint16), ("lt", ctypes.c_uint8),
                ("rt", ctypes.c_uint8), ("lx", ctypes.c_int16), ("ly", ctypes.c_int16),
                ("rx", ctypes.c_int16), ("ry", ctypes.c_int16)]


class Vibration(ctypes.Structure):
    _fields_ = [("left", ctypes.c_uint16), ("right", ctypes.c_uint16)]


def pads():
    found = {}
    for i in range(4):
        s = State()
        if xinput.XInputGetState(i, ctypes.byref(s)) == 0:
            found[i] = s
    return found


def request(kind, body=b""):
    data = struct.pack("<4sHHIII", b"DSUC", 1001, 4 + len(body), 0, 1234, kind) + body
    return data[:8] + struct.pack("<I", zlib.crc32(data)) + data[12:]


def valid(packet):
    crc = struct.unpack_from("<I", packet, 8)[0]
    return zlib.crc32(packet[:8] + b"\0\0\0\0" + packet[12:]) == crc


def main():
    before = set(pads())
    log = "cliente_independente.log"
    app = subprocess.Popen([os.path.abspath(sys.argv[1]), "run", "--simulate", "--seconds", "14", "--port",
                            str(PORT), "--log", log], stdout=subprocess.DEVNULL)
    try:
        deadline = time.time() + 6
        new = set()
        while not new and time.time() < deadline:
            time.sleep(0.1)
            new = set(pads()) - before
        assert new, "o Xbox virtual não apareceu na XInput"
        slot = new.pop()

        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.settimeout(2)
        server = ("127.0.0.1", PORT)
        sock.sendto(request(0x100001, struct.pack("<I4B", 1, 0, 0, 0, 0)), server)
        info = sock.recv(200)
        assert valid(info) and info[21] == 2 and info[22] == 2, "PortInfo inválido"

        seen, lt, rt, lx, right, motion = 0, 0, 0, [], [], []
        xinput.XInputSetState(slot, ctypes.byref(Vibration(65535, 30000)))
        end, renewed = time.time() + 9, 0
        while time.time() < end:
            if time.time() - renewed > 1:
                sock.sendto(request(0x100002, bytes(8)), server)
                renewed = time.time()
            packet = sock.recv(200)
            assert len(packet) == 100 and valid(packet), "PadData inválido"
            motion.append(struct.unpack_from("<IQ6f", packet[32:36] + packet[68:100]))
            s = pads()[slot]
            seen |= s.buttons
            lt, rt = max(lt, s.lt), max(rt, s.rt)
            lx.append(s.lx)
            right.append(s.rx)
        xinput.XInputSetState(slot, ctypes.byref(Vibration(0, 0)))
        time.sleep(0.5)

        assert seen == 0xF3FF, f"botões vistos: {seen:04X}"  # XInput não mostra o Guia
        assert lt == 255 and rt == 255, "gatilhos"
        assert max(lx) > 32000 and min(lx) < -32000 and min(right) > 32000, "analógicos"
        first, last = motion[0], motion[-1]
        assert last[0] - first[0] == len(motion) - 1, "pacotes DSU perdidos"
        assert last[1] > first[1], "tempo do movimento"
        ax, ay, az, pitch, yaw, roll = last[2:]
        assert abs(ay + 1) < 0.01 and abs(ax) + abs(az) < 0.01, "gravidade"
        assert abs(yaw + 90) < 0.5 and abs(pitch) + abs(roll) < 0.01, "giroscópio"
        text = open(log, encoding="utf-8").read()
        assert "vibração LIGADA" in text and "vibração DESLIGADA" in text, "vibração"
        print(f"OK: XInput slot {slot}, {len(motion) / 9:.0f} pacotes DSU/s, vibração ida e volta")
    finally:
        app.wait(timeout=20)
    time.sleep(1)
    assert set(pads()) == before, "o Xbox virtual continuou conectado depois de sair"
    print("OK: controle virtual removido ao sair")


main()
