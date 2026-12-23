"""LtVox inline tags and one outstanding real-time control packet. No I/O."""
import re
import time

STYLES = {1: '自然', 2: '播报', 3: '欢快', 4: '温柔', 5: '严肃', 6: '紧急'}
LEGACY = {0: '明亮', 1: '自然', 2: '清晰', 3: '欢快'}
PAUSES = (0.10, 0.20, 0.34, 0.52, 0.74, 1.00, 1.30, 1.65, 2.05, 2.50, 3.00)
EXTENDED = re.compile(r'\[m0?[4-6]\]')
BASIC = {'s': '语速', 't': '音调', 'e': '表现力', 'p': '停顿'}
ADVANCED = {'c': '语调节奏', 'w': '时值摆动', 'j': '愉悦', 'b': '明亮', 'f': '柔和'}
DEFAULTS = {'s': 15, 't': 5, 'e': 5, 'p': 5, 'c': 5, 'w': 5, 'j': 5, 'b': 5, 'f': 5, 'm': 3}
MAXIMUM = {k: (30 if k == 's' else 6 if k == 'm' else 10) for k in DEFAULTS}
TAG = re.compile(r'\[([stepcwjbfm])([0-9]{1,2})\]|\[r\]')


def format_tags(values):
    return ''.join(f'[{k}{values[k]}]' for k in DEFAULTS if k in values)


def decode_tags(text):
    """Return a partial update, including resets in sequence, or None for text."""
    i, result = 0, {}
    text = text.strip()
    while i < len(text):
        tag = TAG.match(text, i)
        if tag is None:
            return None
        key, number = tag.groups()
        if not key:
            result = DEFAULTS.copy()
        elif int(number) <= MAXIMUM[key]:
            result[key] = int(number)
        else:
            return None
        i = tag.end()
        while i < len(text) and text[i] in ' \t':
            i += 1
    return result or None


class Settings:
    """One coalesced update behind one ACK. All callbacks run on the Tk thread."""
    INTERVAL = 0.16
    TIMEOUT = 4.0

    def __init__(self):
        self.auto = True
        self.clear()

    def clear(self):
        self.values = DEFAULTS.copy()
        # Offline editing uses the latest controls. Once connected, wait
        # for READY before transmitting a tag specific to the new renderer.
        self.six = None
        self.supported = None
        self.dirty = set()
        self.reset_dirty = False
        self.inflight = None
        self.next_send = 0.0
        self.wait_until = 0.0
        self.pending = set()
        self.reset_pending = False
        self.status = '未读取设备参数'

    def set_auto(self, enabled):
        self.auto = enabled
        if not enabled:
            self.pending.clear()
            self.reset_pending = False

    def _edit(self, keys):
        self.dirty.update(keys)
        if self.auto and self.supported:
            self.pending.update(keys)

    def unsupported(self, text):
        if self.six is not True and EXTENDED.search(text):
            if self.six is None:
                return '请在设备空闲时点击「读取」，确认六语气支持。'
            return '当前固件不支持 m4～m6，请改用 m0～m3。'
        return ''

    def change(self, key, value):
        if key == 'm' and value > 3 and self.six is False:
            return
        if self.values[key] != value:
            self.values[key] = value
            self._edit([key])

    def reset(self):
        self.values.update(DEFAULTS)
        self.reset_dirty = True
        self._edit(DEFAULTS)
        if self.auto and self.supported:
            self.reset_pending = True

    def apply(self):
        if self.supported:
            self.pending.update(self.dirty)
            self.reset_pending = self.reset_dirty

    def next_command(self, now=None):
        now = time.monotonic() if now is None else now
        if not self.supported or not self.pending or self.inflight or now < self.next_send:
            return None
        # A live delta must leave any independent inline settings untouched.
        tags = {k: self.values[k] for k in self.pending}
        if self.reset_pending:
            return '[r]' + format_tags({k: v for k, v in tags.items() if v != DEFAULTS[k]})
        return format_tags(tags)

    def track(self, line, now=None):
        """Track a successful write, including a command typed into the text box."""
        now = time.monotonic() if now is None else now
        query = line == '/ctrl'
        update = DEFAULTS if query else decode_tags(line)
        if update is None:
            return
        self.pending.difference_update(update)
        self.dirty.difference_update(update)
        if query or '[r]' in line:
            self.reset_pending = self.reset_dirty = False
        self.inflight = line
        self.wait_until = now + self.TIMEOUT
        self.next_send = now + self.INTERVAL

    def failed(self, message):
        # Never retry unacknowledged writes on a possibly different command stream.
        if self.inflight and self.inflight != '/ctrl':
            self.dirty.update(decode_tags(self.inflight) or ())
        self.inflight = None
        self.pending.clear()
        self.reset_pending = False
        self.supported = None
        self.status = message

    def expired(self, now=None):
        now = time.monotonic() if now is None else now
        if self.inflight and now >= self.wait_until:
            self.failed('确认超时，请空闲时读取参数')
            return True
        return False

    def receive(self, line):
        if line.startswith('READY'):
            tokens = line.split()
            self.supported = '/ctrl' in tokens
            self.six = self.supported and 'm=6' in tokens
            if self.six is False and self.values['m'] > 3:
                self.dirty.discard('m')
                self.pending.discard('m')
                self.values['m'] = DEFAULTS['m']
                self.status = '当前固件仅支持 m0～m3，请点击「读取」'

            if not self.supported:
                self.pending.clear()
                self.reset_pending = False
        elif line.startswith('CTRL OK '):
            latest = decode_tags(line[8:])
            if not latest or latest.keys() != DEFAULTS.keys():
                self.failed('回显格式有误，请重新读取')
                return
            self.supported = True
            self.inflight = None
            # A delayed response must not undo the user's latest slider motion.
            self.values.update((k, v) for k, v in latest.items() if k not in self.dirty)
            self.status = '已确认，作用于后续合成'
        elif (line.startswith('CTRL REJECT') or
              self.inflight and line.startswith(('LIVE_REJECT', 'REJECT'))):
            self.failed('设置被拒绝，请重新读取')

    def hint(self, connected):
        if not connected:
            return '离线编辑，可把标签插入文本'
        if self.inflight:
            return '等待设备确认'
        if self.pending:
            return '等待安全发送时机'
        if self.supported is False:
            return '当前固件未声明参数控制'
        if self.supported is None:
            return self.status if self.status != '未读取设备参数' else '空闲时点「读取」同步参数'
        if self.dirty:
            return '有未发送的修改，点「应用」发送'
        return self.status
