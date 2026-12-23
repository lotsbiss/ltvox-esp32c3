"""Transport-independent sender for the S3 /read protocol. No device I/O on import."""
import re


class PullSender:
    """One transfer. Only the supplied write callback is used for transmission.

    Call start(write) once when the device is ready. Pass each complete device
    line to on_line(line, write), without log prefixes. Both methods return the
    number of bytes written, including the header for start(). Stop polling this
    transfer once done is true. If error is nonempty the transfer was rejected
    or terminated early. Discard this instance on disconnect, reset or timeout.
    """

    def __init__(self, text):
        if isinstance(text, str):
            self._data = text.encode('utf-8')
        elif isinstance(text, bytes):
            text.decode('utf-8', 'strict')
            self._data = text
        else:
            raise TypeError("text must be str or UTF-8 bytes")
        self.size = len(self._data)
        if not 0 < self.size <= 16*1024*1024 or b'\0' in self._data:
            raise ValueError("Expected a nonempty UTF-8 payload without NUL, up to 16 MiB")
        self.sent = 0
        self.done = False
        self.error = ''
        self._started = False

    def _stop(self, reason):
        self.error = reason
        self.done = True
        self._data = b''
        return 0

    def _send(self, data, write):
        # A partial write retries only its unsent suffix. Never resend the
        # entire block, because the device has already counted the prefix.
        pos = 0
        try:
            while pos < len(data):
                n = write(data[pos:])
                if type(n) is not int or not 0 < n <= len(data) - pos:
                    raise OSError("Incomplete S3 write")
                pos += n
        except Exception as exc:
            self._stop(str(exc) or 'Write failed')
            raise
        return pos

    def start(self, write):
        if self._started:
            raise ValueError("Transfer already started")
        self._started = True
        return self._send(f'/read {self.size}\n'.encode('ascii'), write)

    def on_line(self, line, write):
        if self.done:
            return 0
        if not self._started:
            raise ValueError("Call start before processing a response")
        if isinstance(line, bytes):
            line = line.decode('utf-8', 'replace')
        line = line.rstrip('\r\n')
        if line == 'READY' or line.startswith('READY '):
            return self._stop('' if self.sent == self.size else 'READY before all bytes were sent')
        if line.startswith(('REJECT', 'PLAY FAILED', 'ERROR ', 'Guru Meditation', 'ESP-ROM:', 'assert failed')):
            return self._stop(line)
        if not line.startswith('PULL'):
            return 0
        match = re.fullmatch(r'PULL ([1-9][0-9]?)', line)
        if not match or int(match[1]) > min(96, self.size-self.sent):
            self._stop(f'Invalid request {line!r} with {self.size-self.sent} bytes pending')
            raise ValueError(self.error)
        n = int(match[1])
        sent = self._send(self._data[self.sent:self.sent+n], write)
        self.sent += sent
        if self.sent == self.size:
            self._data = b''
        return sent
