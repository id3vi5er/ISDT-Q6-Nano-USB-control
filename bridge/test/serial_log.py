"""Restarts the bridge and prints its messages: serial_log.py PORT [SECONDS]"""
import sys, time, serial
p = serial.Serial(); p.port, p.baudrate, p.timeout = sys.argv[1], 115200, .2
p.dtr = p.rts = False
p.open()
p.rts = True; time.sleep(.1); p.rts = False
end = time.monotonic() + float((sys.argv[2:] or [10])[0])
while time.monotonic() < end:
    sys.stdout.write(p.read(4096).decode("utf-8", "replace")); sys.stdout.flush()
