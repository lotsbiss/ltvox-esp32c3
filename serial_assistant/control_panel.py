"""Tk side panel for pronunciation controls."""
import tkinter as tk
from tkinter import ttk
from tkinter import font as tkfont
from prosody import ADVANCED, BASIC, DEFAULTS, LEGACY, MAXIMUM, PAUSES, STYLES, format_tags

INK = '#193857'
SUBTLE = '#50627a'
ACCENT = '#006f68'
PAPER = '#ffffff'


DESCRIPTIONS = {
    0: '明亮（兼容设置）', 1: '平实舒展', 2: '咬字清晰，节奏平稳',
    3: '起伏活泼（默认）', 4: '语速偏慢，轻声收尾',
    5: '音调较低，停顿分明', 6: '重音突出，语速偏快',
}


def display(key, value, legacy=False):
    if key == 's':
        step = .02 if legacy else (.4 if value < 15 else .5) / 15
        return f's{value}  ·  {1 + (value-15)*step:.2f}×'
    if key == 't':
        pitch = (value-5)*(.6 if legacy else 1)
        return f't{value}  ·  {pitch:+.1f} 半音'
    if key == 'p':
        scale = (value+5)/10 if legacy else PAUSES[value]
        return f'p{value}  ·  {scale:.2f}×'
    return f'{key}{value}  ·  {value}/10'


class ControlPanel(tk.Frame):
    def __init__(self, master, state, actions, **kwargs):
        super().__init__(master, bg=PAPER, **kwargs)
        self.state = state
        self.actions = actions
        self.rendering = False
        self.fields = {}
        self.sliders = {}
        self.displays = {}
        self.buttons = {}
        self.values = tk.StringVar()
        self.auto = tk.BooleanVar(value=True)
        self.note = tk.StringVar()
        plain = ('Microsoft YaHei UI', 10)
        small = ('Microsoft YaHei UI', 9)
        self.unit = max(10, tkfont.Font(self, font=plain).measure('声'))
        u = self.unit
        self.columnconfigure(0, weight=1)
        self.rowconfigure(2, weight=1)
        head = tk.Frame(self, bg=PAPER)
        head.grid(row=0, sticky='ew', padx=u, pady=(u//2, 2))
        tk.Label(head, text='声音调节', font=('Microsoft YaHei UI', 12, 'bold'),
                 bg=PAPER, fg=INK).pack(side='left')
        tk.Checkbutton(head, text='自动发送', font=small, cursor='hand2', bg=PAPER,
                       activebackground=PAPER, fg=ACCENT, variable=self.auto,
                       command=lambda: actions['auto'](self.auto.get())).pack(side='right')

        self.presets = {}
        self.style_mode = None
        self.style_note = tk.StringVar()
        self.styles = tk.Frame(self, bg=PAPER)
        self.styles.grid(row=1, sticky='ew', padx=u, pady=(2, u//2))
        self.fields['m'] = tk.IntVar(value=DEFAULTS['m'])
        caption = tk.Frame(self.styles, bg=PAPER)
        caption.pack(fill='x', pady=(0, 3))
        tk.Label(caption, text='语气', font=plain, bg=PAPER, fg=INK).pack(side='left')
        tk.Label(caption, textvariable=self.style_note, font=small,
                 bg=PAPER, fg=SUBTLE).pack(side='right')
        self.style_row = tk.Frame(self.styles, bg=PAPER)
        self.style_row.pack(fill='x')

        book = self.book = ttk.Notebook(self)
        book.grid(row=2, sticky='nsew', padx=u)
        for title, fields in [('常用', BASIC), ('高级', ADVANCED)]:
            tab = tk.Frame(book, bg=PAPER, padx=u//2, pady=3)
            book.add(tab, text=f'  {title}  ')
            tab.columnconfigure(1, weight=1)
            for row, (key, label) in enumerate(fields.items()):
                tab.rowconfigure(row, weight=1)
                left = tk.Label(tab, text=label, font=plain, fg=INK, bg=PAPER, anchor='w')
                left.grid(row=row, column=0, sticky='w')
                var = self.fields[key] = tk.IntVar(value=state.values[key])
                slider = self.sliders[key] = tk.Scale(
                    tab, from_=0, to=MAXIMUM[key], resolution=1, orient='horizontal',
                    showvalue=False, variable=var, length=u*9, width=max(9, u-3), bd=1,
                    bg=ACCENT, activebackground='#168f85', troughcolor='#dce6ef',
                    highlightthickness=1, highlightbackground=PAPER, highlightcolor=ACCENT,
                    sliderlength=u+3, sliderrelief='flat', takefocus=True, cursor='hand2')
                slider.grid(row=row, column=1, sticky='ew', padx=(u//2, 4), pady=4)
                slider.bind('<Double-Button-1>', lambda event, k=key: self.default(k))
                self.displays[key] = tk.StringVar()
                tk.Label(tab, textvariable=self.displays[key], font=small, bg=PAPER, fg=ACCENT,
                         anchor='e', width=14).grid(row=row, column=2, sticky='e')
                var.trace_add('write', lambda *args, k=key: self.change(k))

        codes = tk.Entry(self, readonlybackground='#edf3f8', fg=INK, font=('Consolas', 9),
                         width=50, textvariable=self.values, justify='center',
                         relief='flat', bd=0, state='readonly', selectbackground=ACCENT)
        codes.grid(row=3, sticky='ew', padx=u, pady=(u//2, 0), ipady=4)
        buttons = tk.Frame(self, bg=PAPER)
        buttons.grid(row=4, sticky='ew', padx=u, pady=(u//2, 0))
        for idx, (key, title) in enumerate((('read', '读取'), ('reset', '恢复默认'),
                                            ('insert', '插入标签'), ('apply', '应用'))):
            buttons.columnconfigure(idx, weight=1)
            b = self.buttons[key] = tk.Button(
                buttons, text=title, font=small, relief='flat', bd=0, padx=4, pady=4,
                cursor='hand2', command=actions[key], bg=ACCENT if key == 'apply' else '#e4edf5',
                fg=PAPER if key == 'apply' else INK, activebackground='#b9dbdf')
            b.grid(row=0, column=idx, sticky='ew', padx=1)
        tk.Label(self, textvariable=self.note, bg=PAPER, fg=SUBTLE, font=small, anchor='w').grid(
            row=5, sticky='ew', padx=u, pady=(3, u//2))
        self.refresh(False)

    def show_presets(self, legacy):
        if self.style_mode != legacy:
            self.style_mode = legacy
            for w in self.presets.values():
                w.destroy()
            self.presets.clear()
            choices = LEGACY if legacy else STYLES
            for number, title in choices.items():
                btn = tk.Radiobutton(
                    self.style_row, text=title, variable=self.fields['m'], value=number,
                    indicatoron=False, relief='flat', offrelief='flat', bd=0, bg='#edf3f8',
                    fg=INK, font=('Microsoft YaHei UI', 10), cursor='hand2',
                    selectcolor='#a7e3d6', activebackground='#ccece6', padx=2, pady=4,
                    command=lambda: self.change('m'))
                btn.pack(side='left', expand=True, fill='x', padx=1)
                self.presets[number] = btn
        mode = self.state.values['m']
        description = '四语气兼容模式' if legacy else DESCRIPTIONS[mode]
        self.style_note.set(f'[m{mode}]  {description}')

    def change(self, key):
        if not self.rendering:
            self.actions['edit'](key, self.fields[key].get())

    def default(self, key):
        self.fields[key].set(DEFAULTS[key])
        return 'break'

    def refresh(self, connected):
        self.rendering = True
        try:
            legacy = connected and self.state.six is False
            self.show_presets(legacy)
            for key, value in self.state.values.items():
                if self.fields[key].get() != value:
                    self.fields[key].set(value)
                if key in self.displays:
                    self.displays[key].set(display(key, value, legacy))
            self.values.set(format_tags(self.state.values))
            self.note.set(self.state.hint(connected))
        finally:
            self.rendering = False
