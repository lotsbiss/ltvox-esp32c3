"""Desktop console for LtVox. Open a port only on request."""
from datetime import datetime
import ctypes
import codecs
from pathlib import Path
import argparse
import re
import sys
import tkinter as tk
from tkinter import ttk, filedialog
import serial
from serial.tools import list_ports

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("port", nargs="?", help="COM port or device path, e.g. COM5 or /dev/ttyUSB0")
parser.add_argument("--log-dir", type=Path, help="Optional local directory for UTF-8 TX/RX logs")
args = parser.parse_args()
log = None
if args.log_dir:
    args.log_dir.mkdir(parents=True, exist_ok=True)
    log = (args.log_dir / datetime.now().strftime('%Y%m%d-%H%M%S-%f.log')).open('x', encoding='utf-8', buffering=1)
try:
    ctypes.windll.shcore.SetProcessDpiAwareness(1)
except Exception:
    pass
app = tk.Tk()
app.title('LtVox 轻语  ·  ESP32-C3 三声线')
app.configure(bg='#edf2f7')
app.geometry(f'{min(1020, app.winfo_screenwidth()-60)}x{min(700, app.winfo_screenheight()-100)}')
app.minsize(730, 430)
font = ('Microsoft YaHei UI', 10)
app.option_add('*Font', font)
link = None
rx = 0
tx = 0
pending = ''
last_rx = None
reader = None
flow_ready = False
flow_seen = False
live = False
awaiting_ack = False
decoder = codecs.getincrementaldecoder('utf-8')('replace')
ansi = re.compile(r'\x1b\[[0-9;]*[a-zA-Z]')

def button(parent, title, fn, primary=False):
    return tk.Button(parent, text=title, command=fn, relief='flat', bd=0, cursor='hand2',
                     padx=12, pady=5, font=font, fg='white' if primary else '#193857',
                     bg='#006f68' if primary else '#dce6ef', activebackground='#b9dbdf')

top = tk.Frame(app, bg='#14283e', padx=17, pady=12)
top.pack(fill='x')
tk.Label(top, text='LtVox 轻语  /  ESP32-C3', font=('Segoe UI', 15, 'bold'),
         bg='#14283e', fg='white').pack(side='left')
status = tk.Label(top, text='未连接', bg='#14283e', fg='#ffd69a', font=font)
status.pack(side='right')
bar = tk.Frame(app, bg='#edf2f7')
bar.pack(fill='x', padx=15, pady=10)
port = ttk.Combobox(bar, width=9, values=[p.device for p in list_ports.comports()],
                    postcommand=lambda: port.configure(values=[p.device for p in list_ports.comports()]))
port.configure(width=16)
if args.port:
    port.set(args.port)
elif port['values']:
    port.current(0)
port.pack(side='left')
tk.Label(bar, text='115200  ·  8N1  ·  UTF-8', fg='#405773', bg='#edf2f7').pack(side='left', padx=12)
toggle = button(bar, '连接', lambda: disconnect() if link else connect())
toggle.pack(side='left')
button(bar, '复位 RTS', lambda: reset()).pack(side='left', padx=7)
button(bar, '清屏', lambda: clear()).pack(side='right')
scroll = tk.BooleanVar(value=True)
tk.Checkbutton(bar, text='自动滚动', variable=scroll, bg='#edf2f7').pack(side='right', padx=8)
bottom = tk.Frame(app, bg='#edf2f7')
bottom.pack(side='bottom', fill='x', padx=15, pady=10)
voices = tk.Frame(bottom, bg='#edf2f7')
voices.pack(fill='x',pady=(0,8))
for tag, title in (('[01]', '01 男声'), ('[02]', '02 女声'), ('[03]', '03 女声')):
    button(voices, title, lambda code=tag: send(code)).pack(side='left',padx=(0,6))
button(voices, '三人对话', lambda: start_reader((Path(__file__).resolve().parent.parent/'examples'/'dialogue.txt').read_text(encoding='utf-8'))).pack(side='right')
tk.Label(voices,text='点击换声，输入 [02]你好。 指定台词',font=font,bg='#edf2f7',fg='#405773').pack(side='left',padx=5)
row = tk.Frame(bottom, bg='#edf2f7')
row.pack(fill='x')
button(row, '测试音', lambda: send('/tone')).pack(side='left')
button(row, '重播示例', lambda: send('/demo')).pack(side='left', padx=7)
button(row, '测速', lambda: send('/bench')).pack(side='left', padx=(0,7))
button(row, '长文…', lambda: open_reader()).pack(side='left', padx=(0,7))
entry = tk.Entry(row, relief='flat', font=('Microsoft YaHei UI', 11), bg='white')
entry.pack(side='left', fill='x', expand=True, ipady=5, padx=(3,8))
entry.insert(0,'你好！')
entry.bind('<Return>', lambda event: send(entry.get()))
button(row, '发送 ↵', lambda: send(entry.get()), True).pack(side='right')
footer = tk.Label(bottom, text='', fg='#50627a', bg='#edf2f7', anchor='w', font=('Microsoft YaHei UI',9))
footer.pack(fill='x', pady=(7,0))
panel = tk.Frame(app, bg='#101e30')
panel.pack(fill='both', expand=True, padx=15)
out = tk.Text(panel, wrap='char', font=('Consolas',11), bg='#101e30', fg='#edf5ff',
              padx=13, pady=10, relief='flat', state='disabled', spacing3=3, height=8,
              selectbackground='#31577d', insertbackground='white')
sb = ttk.Scrollbar(panel, command=out.yview)
out.configure(yscrollcommand=sb.set)
sb.pack(side='right', fill='y')
out.pack(side='left', fill='both', expand=True)
for tag, color in [('time','#829ab4'),('RX','#64e4c4'),('TX','#ffcf80'),('SYS','#91bfff'),('ERR','#ff8989')]:
    out.tag_configure(tag, foreground=color)

def show(tag, value):
    stamp = datetime.now().strftime('%H:%M:%S.%f')[:-3]
    global log
    if log:
        try:
            log.write(f'{stamp} {tag:3}  {value}\n')
        except OSError:
            log = None
            show('ERR', '日志写入失败，已停止记录')
    out.configure(state='normal')
    out.insert('end', stamp+'  ', 'time')
    out.insert('end', f'{tag:3}  ', tag)
    out.insert('end', value+'\n', tag if tag != 'RX' else ())
    if int(out.index('end-1c').split('.')[0]) > 4000:
        out.delete('1.0','401.0')
    out.configure(state='disabled')
    if scroll.get():
        out.see('end')

def clear():
    out.configure(state='normal')
    out.delete('1.0','end')
    out.configure(state='disabled')

def counts():
    hint = '发送短句或点击测速，收到 READY 后可发送长文'
    if flow_seen:
        hint = '流式固件已就绪，长文支持 UTF-8 文本' if flow_ready else '流式合成中，请等待 READY'
    if reader:
        hint = f'长文已发送 {reader.sent:,} / {reader.size:,} 字节，等待播放结束'
    if live:
        hint = '等待设备确认' if awaiting_ack else '可换声或追加一行台词，最多 96 字节'
    logname = Path(log.name).name if log else '未启用'
    footer.config(text=f'RX  {rx:,} B    TX  {tx:,} B     |     {hint}      |      日志  {logname}')

def clear_reader():
    global reader, flow_ready, flow_seen, live, awaiting_ack
    live = awaiting_ack = False
    reader = None
    flow_ready = flow_seen = False

def start_reader(text):
    global reader, tx, flow_ready
    if not link or not flow_ready or reader:
        show('ERR','请等待流式固件返回带 /read 的 READY。刚连接时可先点“测速”。')
        return False
    if not text.strip():
        show('ERR','请输入需要朗读的文字。')
        return False
    try:
        from flow_sender import PullSender
        transfer = PullSender(text)
        tx += transfer.start(link.write)
    except (ImportError, OSError, ValueError) as exc:
        show('ERR',str(exc))
        return False
    reader = transfer
    flow_ready = False
    show('TX',f'/read {reader.size}')
    counts()
    return True

def reader_response(line):
    global tx, reader, flow_ready, flow_seen, live, awaiting_ack
    if line.startswith('LIVE READY ') and (not reader or reader.sent == reader.size):
        live, awaiting_ack = True, False
    if line.startswith(('VOICE ', 'QUEUED ', 'LIVE_REJECT ')):
        awaiting_ack = False
    if line.startswith(('READY','PCM ','REJECT','ESP-ROM:', 'Guru Meditation')):
        live = awaiting_ack = False
    if line.startswith('READY'):
        flow_ready = flow_seen = '/read N' in line
    elif line.startswith(('ESP-ROM:', 'Guru Meditation')):
        flow_ready = flow_seen = False
    if reader:
        try:
            tx += reader.on_line(line, link.write)
        except (OSError, ValueError) as exc:
            show('ERR',str(exc))
            reader = None
            return
        if reader.done:
            if reader.error:
                show('ERR',f'长文未完成，{reader.error}')
            else:
                show('SYS',f'长文已完成，已发送 {reader.sent:,} 个 UTF-8 字节。')
            reader = None

def open_reader():
    popup = tk.Toplevel(app)
    popup.title('长文朗读')
    popup.geometry('680x460')
    popup.minsize(460,300)
    popup.transient(app)
    tk.Label(popup,text='粘贴文字或载入 UTF-8 文件。换行和标点会原样发送。',anchor='w').pack(fill='x', padx=14, pady=10)
    editor = tk.Text(popup,wrap='char',undo=True,relief='flat',padx=10,pady=10)
    actions = tk.Frame(popup)
    actions.pack(side='bottom',fill='x',padx=14,pady=12)
    editor.pack(fill='both',expand=True,padx=14)
    def load_text():
        file = filedialog.askopenfilename(parent=popup,filetypes=[('文本','*.txt'),('所有文件','*')])
        if not file:
            return
        try:
            if Path(file).stat().st_size > 16*1024*1024:
                raise ValueError('长文文件上限为 16 MiB')
            value = Path(file).read_bytes().decode('utf-8-sig')
        except (OSError,ValueError) as exc:
            show('ERR',str(exc))
            return
        editor.delete('1.0','end')
        editor.insert('1.0',value)
    def speak():
        if start_reader(editor.get('1.0','end-1c')):
            popup.destroy()
    button(actions,'载入文件…',load_text).pack(side='left')
    button(actions,'开始朗读',speak,True).pack(side='right')
    editor.focus_set()

def disconnect():
    global link, pending
    clear_reader()
    if link:
        link.close()
        link = None
        show('SYS','已释放串口')
    if pending:
        show('RX', pending)
        pending = ''
    decoder.reset()
    port.configure(state='normal')
    toggle.configure(text='连接')
    status.configure(text='未连接',fg='#ffd69a')

def connect():
    global link
    try:
        device = port.get().strip()
        if not device:
            raise ValueError('请先选择串口')
        if sys.platform == 'win32':
            device = device.upper()
            if not re.fullmatch(r'COM[1-9][0-9]*', device):
                raise ValueError('请选择有效的 COM 端口')
        elif not device.startswith('/dev/') or not Path(device).is_char_device():
            raise ValueError('请选择 /dev 下的串口设备')
        s = serial.Serial(None, 115200, timeout=0, write_timeout=0.5)
        s.dtr = s.rts = False
        s.port = device
        s.open()
        link = s
        port.configure(state='disabled')
        toggle.configure(text='断开')
        status.configure(text=f'●  已连接   {device}   /   115200', fg='#74eac9')
        show('SYS',f'{device} 已打开。TX 为电脑发送，RX 为 ESP32 返回。')
    except (OSError, ValueError) as exc:
        show('ERR',str(exc))

def send(line):
    global tx, flow_ready, awaiting_ack
    if not link:
        return show('ERR','请先连接')
    if live:
        if awaiting_ack:
            return show('ERR','请等待上一条换声或追加指令确认。')
        if line.startswith('/') or len(line.encode()) > 96 or '\n' in line or '\r' in line:
            return show('ERR','朗读中只接收声线标签或单行台词，最多 96 字节。长文和命令请等待 READY。')
    elif reader or (flow_seen and not flow_ready):
        return show('ERR','当前还在播放，请等待 READY。')
    if flow_seen and (len(line.encode()) > 96 or '\n' in line or '\r' in line):
        return start_reader(line)
    if not line.strip() or len(line.encode()) > 96 or any(c in line for c in '\r\n\0'):
        return show('ERR','请发送单行文本，限 1 至 96 个 UTF-8 字节')
    try:
        data = (line+'\n').encode()
        n = link.write(data)
        if n != len(data):
            raise OSError('串口只写入了部分数据')
        awaiting_ack = live
        flow_ready = False
        tx += n
        show('TX',line)
        counts()
    except OSError as exc:
        show('ERR',str(exc))
        disconnect()

def reset():
    if link:
        clear_reader()
        try:
            show('SYS','复位请求：DTR 释放，RTS 拉低 120 ms')
            link.dtr = False
            link.rts = True
            app.after(120, release, link)
        except OSError as exc:
            show('ERR',str(exc))
            disconnect()

def release(device):
    if device is link:
        try:
            device.rts = False
            show('SYS','RTS 已释放')
        except OSError as exc:
            show('ERR',str(exc))
            disconnect()

def poll():
    global rx, pending, last_rx
    if link:
        try:
            data = link.read(min(8192,link.in_waiting))
            if data:
                rx += len(data)
                last_rx = datetime.now()
                pending += decoder.decode(data)
                parts = pending.split('\n')
                pending = parts.pop()
                for line in parts:
                    line = ansi.sub('',line.rstrip('\r'))
                    show('RX',line)
                    reader_response(line)
                counts()
            elif pending and (datetime.now()-last_rx).total_seconds() > .4:
                show('RX',ansi.sub('',pending.rstrip('\r')))
                pending = ''
        except OSError as exc:
            show('ERR',str(exc))
            disconnect()
    app.after(8 if reader else 25, poll)


def finish():
    disconnect()
    if log:
        log.close()
    app.destroy()

app.protocol('WM_DELETE_WINDOW',finish)
if args.port:
    connect()
counts()
poll()
entry.selection_range(0, 'end')
entry.focus_set()
app.mainloop()
