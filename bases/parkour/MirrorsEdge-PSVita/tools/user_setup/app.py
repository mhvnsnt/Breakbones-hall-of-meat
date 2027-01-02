"""Player commands and optional Tk front end."""
import argparse
import json
import os
from pathlib import Path
import queue
import signal
import subprocess
import sys
import threading

from . import APP_DATA, tr
from . import detect, pipeline, transfer
from .manifest import InvalidManifest, checked

DEFAULT_OUTPUT = Path.home() / 'ux0_data_ready'
DEFAULT_TOOLS = (Path(sys.executable).parent if getattr(sys, 'frozen', False) else Path.cwd()) / 'cook-tools'


class Parser(argparse.ArgumentParser):
    def error(self, message):
        if self.as_json:
            print(json.dumps(dict(ok=False, error=message)))
            self.exit(2)
        super().error(message)


def find_game(game, lang):
    if game:
        return game
    options = detect.find()
    if len(options) == 1:
        return next(iter(options))
    raise ValueError(tr(lang, 'Select an installation with --game', 'Sélectionnez une installation avec --game')
                     + ' — ' + ', '.join(map(str, options)))


def player_error(exc, lang):
    if isinstance(exc, InvalidManifest):
        return tr(lang, f'{exc} is empty or damaged. Restore it or run a full conversion in a new folder.',
                  f'{exc} est vide ou endommagé. Restaurez-le ou relancez une conversion complète dans un nouveau dossier.')
    return str(exc)


def execute(a):
    t = lambda en, fr: tr(a.lang, en, fr)

    def report(step, total, label, pct):
        if not a.json:
            print(f'[{step}/{total}] {pct}%  {label}', file=sys.stderr, flush=True)

    if a.tutorial_only and (a.action not in ('cook', 'plan') or a.vpk or a.export_dir or (a.usb and a.ftp)):
        raise ValueError(t('Choose one tutorial destination (PC, USB or FTP).',
                           'Choisissez une destination pour le tutoriel (PC, USB ou FTP).'))
    if a.action == 'detect':
        games = {a.game: 'PC'} if a.game else detect.find()
        results = [dict(detect.validate(p, a.output, a.lang, chapters=a.chapters), store=store)
                   for p, store in games.items()]
        if not results:
            raise ValueError(t('Game not found. Use --game.', 'Jeu introuvable. Utilisez --game.'))
        return dict(ok=any(r['ok'] for r in results), installations=results)
    if a.action in ('plan', 'cook'):
        return pipeline.cook(find_game(a.game, a.lang), a.output, a.tools_dir, text_langs=a.text_langs,
                             voice_langs=a.voice_langs, chapters=a.chapters, lang=a.lang,
                             dry_run=a.action == 'plan' or a.dry_run, callback=report,
                             tutorial_only=a.tutorial_only, usb=a.usb, ftp=a.ftp)
    if a.action == 'shrink':
        return transfer.shrink(a.output, dry_run=a.dry_run, callback=report)
    if a.action == 'verify':
        folder = checked(a.output.expanduser().resolve(), APP_DATA)
        files = transfer.verified_output(folder)
        return dict(ok=True, files=len(files), output=str(folder))
    if sum(bool(x) for x in (a.usb, a.ftp, a.export_dir)) != 1 or (a.vpk and not a.ftp):
        raise ValueError(t('Select one destination. VPK requires FTP.', 'Choisissez une destination. VPK exige FTP.'))
    if a.ftp:
        return transfer.ftp(a.output, a.ftp, a.vpk, callback=report, lang=a.lang)
    return transfer.local(a.output, a.usb or a.export_dir, usb=bool(a.usb), callback=report)


def main(argv=None):
    parser = Parser(prog='ME-Setup' if getattr(sys, 'frozen', False) else 'python3 -m tools.user_setup', allow_abbrev=False,
        description='Mirror’s Edge • PS Vita | Choose a command',
        epilog='plan --chapters base | cook --tools-dir PATH | shrink --output PATH --dry-run | transfer --usb PATH')
    parser.add_argument('action', nargs='?', choices=['detect', 'plan', 'cook', 'shrink', 'transfer', 'verify'])
    parser.add_argument('--lang', choices=['en', 'fr'], default='en')
    parser.add_argument('--tutorial-only', action='store_true',
                        help='Update the tutorial (~95 MB) on v0.0.3/v0.0.4 with --output, --usb or --ftp')
    for key in ('cli', 'json', 'dry-run'):
        parser.add_argument('--' + key, action='store_true')
    parser.add_argument('--game', type=Path)
    parser.add_argument('--output', type=Path, default=DEFAULT_OUTPUT)
    parser.add_argument('--tools-dir', type=Path, default=DEFAULT_TOOLS)
    parser.add_argument('--text-langs', default='', metavar='INT,FRA')
    parser.add_argument('--voice-langs', default='', metavar='INT,FRA')
    parser.add_argument('--chapters', default='all', metavar='all|base|sp02,sp03')
    parser.add_argument('--usb', nargs='?', const='auto', metavar='MOUNT')
    parser.add_argument('--ftp', metavar='IP:1337')
    parser.add_argument('--vpk', type=Path)
    parser.add_argument('--export-dir', type=Path)
    parser.as_json = '--json' in (sys.argv[1:] if argv is None else argv)
    a = parser.parse_args(argv)
    if a.tutorial_only and not a.action and (a.cli or a.json or a.usb or a.ftp or a.game):
        a.action = 'cook'
    if not a.action:
        if a.json:
            parser.error('detect | plan | cook | shrink | transfer | verify')
        if not a.cli and not a.json and gui(a):
            return 0
        parser.print_help()
        return 0
    try:
        if a.dry_run and a.action not in ('cook', 'plan', 'shrink'):
            raise ValueError('--dry-run (plan | cook | shrink)')
        result = execute(a)
    except (KeyboardInterrupt, InterruptedError):
        result = dict(ok=False, error=tr(a.lang, 'Cancelled', 'Annulé'), cancelled=True)
    except Exception as exc:
        result = dict(ok=False, error=player_error(exc, a.lang))
    result['message'] = (result.get('done', tr(a.lang, 'Success', 'Succès')) if result['ok']
                         else tr(a.lang, 'Failed', 'Échec'))
    if a.json:
        print(json.dumps(result))
    else:
        display(result, a.lang)
    return 0 if result['ok'] else 130 if result.get('cancelled') else 1


def savings(result, lang):
    if result['dry_run']:
        label = tr(lang, 'files to remove', 'fichiers à supprimer')
    else:
        label = tr(lang, 'files removed', 'fichiers supprimés')
    return f"{result['files']} {label} — {result['bytes'] / 1e9:.3f} {tr(lang, 'GB', 'Go')} ({result['bytes']} B)"


def space_label(peak, vita, lang):
    return tr(lang, f'PC peak ~{peak / 1e9:.1f} GB • Vita ~{vita / 1e9:.1f} GB',
              f'Pic sur PC ~{peak / 1e9:.1f} Go • Vita ~{vita / 1e9:.1f} Go')


def display(result, lang):
    print(result['message'])
    if 'error' in result:
        print(result['error'])
    for row in result.get('installations', []):
        print(f"{row['store']}   {row['game']}")
        print(tr(lang, 'Text', 'Textes'), ', '.join(row['text_langs']))
        print(tr(lang, 'Voice', 'Voix'), ', '.join(row['voice_langs']))
        print(space_label(row['required_bytes'], row['vita_bytes'], lang))
        print(tr(lang, 'Free PC space (GB)', 'Libre sur PC (Go)'), f"{row['free_bytes'] / 1e9:.1f}")
        for error in row['errors']:
            print(error)
    if 'dry_run' in result:
        print(result['output'])
        print(savings(result, lang))
        return
    if 'vita_bytes' in result:
        print(space_label(result['required_bytes'], result['vita_bytes'], lang))
    for key, en, fr in [('output', 'Output', 'Sortie'), ('text_langs', 'Text', 'Textes'),
                        ('voice_langs', 'Voice', 'Voix'), ('chapters', 'Chapters', 'Chapitres'),
                        ('tools', 'Required tools', 'Outils requis'), ('files', 'Files', 'Fichiers'),
                        ('bytes', 'Data bytes sent', 'Octets de données envoyés'), ('path', 'File', 'Fichier')]:
        if key in result:
            value = result[key]
            print(tr(lang, en, fr), ', '.join(value) if isinstance(value, list) else value)
    for i, label in enumerate(result.get('steps', []), 1):
        print(f'{i}. {label}')


def request_shrink(output, language, start, update, cancel):
    from tkinter import messagebox
    path = Path(output).expanduser().resolve()
    title = tr(language, 'Shrink existing data?', 'Réduire les données existantes ?')
    warning = tr(language,
                 'Shrink deletes duplicate .upk files with identical SHA-256 hashes. '
                 'Keep a backup of your saves and data or be ready to convert again if interrupted.',
                 'Cette opération supprime les doublons .upk dont les empreintes SHA-256 sont identiques. '
                 'Gardez une copie de sauvegarde de vos parties et données ou soyez prêt à relancer '
                 'la conversion en cas de coupure.')
    if messagebox.askyesno(title, f'{path}\n\n{warning}', default='no', icon='warning'):
        start(lambda: savings(transfer.shrink(path, callback=update, cancel_event=cancel), language))


def gui(args):
    try:
        import tkinter as tk
        from tkinter import filedialog, ttk
    except ImportError:
        return False
    try:
        root = tk.Tk()
    except tk.TclError:
        return False
    root.title('Mirror’s Edge   /   PS Vita')
    root.columnconfigure(0, weight=1)
    root.minsize(630, 545)
    lang = tk.StringVar(value=args.lang)
    game = tk.StringVar(value=str(args.game or ''))
    output = tk.StringVar(value=str(args.output))
    tools = tk.StringVar(value=str(args.tools_dir))
    texts, voices = tk.StringVar(value=args.text_langs), tk.StringVar(value=args.voice_langs)
    chapters = tk.StringVar(value=args.chapters)
    tutorial = tk.BooleanVar(value=args.tutorial_only)
    mode = tk.StringVar(value='ftp' if args.ftp else 'usb' if args.usb else 'pc')
    target, ftp = tk.StringVar(value=str(args.usb or '')), tk.StringVar(value=args.ftp or '')
    events, cancel = queue.Queue(), threading.Event()
    busy = False

    def t(en, fr):
        return tr(lang.get(), en, fr)

    def start(job):
        nonlocal busy
        if busy:
            return
        busy = True
        cancel.clear()
        bar['value'] = 0
        log.delete('1.0', 'end')
        for widget in controls:
            widget.state(['disabled'])
        stop.state(['!disabled'])
        language = lang.get()

        def worker():
            try:
                events.put(('done', job()))
            except Exception as exc:
                events.put(('error', player_error(exc, language)))

        threading.Thread(target=worker, daemon=True).start()

    def update(i, total, label, pct):
        events.put(('progress', (label, pct)))

    closing = False

    def request_close(*_):
        nonlocal closing
        closing = True

    def tick():
        nonlocal busy
        while not events.empty():
            kind, value = events.get_nowait()
            if kind == 'progress':
                label, pct = value
                bar['value'] = pct
                log.insert('end', f'{pct}%  {label}\n')
            else:
                busy = False
                for widget in controls:
                    widget.state(['!disabled'])
                stop.state(['disabled'])
                if kind == 'done':
                    bar['value'] = 100
                    value = t('Done', 'Terminé') + ' — ' + str(value)
                log.insert('end', value + '\n')
            log.see('end')
        if closing:
            if not busy:
                root.destroy()
                return
            cancel.set()
        root.after(100, tick)

    def inspect():
        try:
            if not game.get():
                game.set(str(find_game(None, lang.get())))
            if tutorial.get():
                pipeline.tutorial_scene.inputs(Path(game.get()), lang.get())
                info.configure(foreground='#228044', text=t('PC tutorial found', 'Tutoriel PC détecté'))
                return
            result = detect.validate(Path(game.get()), Path(output.get()), lang.get(), chapters=chapters.get())
            if not result['ok']:
                raise ValueError('\n'.join(result['errors']))
            store = detect.find().get(Path(result['game']), 'PC')
            info.configure(foreground='#228044', text=store + ' ✓  ' + t('Text', 'Textes') + '  '
                           + ', '.join(result['text_langs']) + '    ' + t('Voice', 'Voix') + '  '
                           + ', '.join(result['voice_langs']))
            if not texts.get():
                texts.set(pipeline.me_languages.of_game(Path(result['game']), None))
            if not voices.get():
                voices.set(','.join(pipeline.me_languages.with_voices(pipeline.codes(texts.get()))))
        except (ValueError, OSError) as exc:
            info.configure(foreground='#ba2838', text=str(exc))

    def browse(var):
        if folder := filedialog.askdirectory():
            var.set(folder)
            if var == game:
                texts.set('')
                voices.set('')
                inspect()

    def prepare():
        paths = Path(game.get()), Path(output.get()), Path(tools.get())
        options = dict(text_langs=texts.get(), voice_langs=voices.get(), chapters=chapters.get(),
                       callback=update, cancel_event=cancel, lang=lang.get())
        if tutorial.get():
            if mode.get() == 'ftp' and not ftp.get().strip():
                log.insert('end', t('Enter the VitaShell IP', 'Saisissez l’adresse IP de VitaShell') + '\n')
                return
            options.update(tutorial_only=True, usb=(target.get() or 'auto') if mode.get() == 'usb' else None,
                           ftp=ftp.get().strip() if mode.get() == 'ftp' else None)
            start(lambda: pipeline.cook(*paths, **options)['done'])
            return
        start(lambda: pipeline.cook(*paths, **options)['output'])

    def shrink():
        request_shrink(output.get(), lang.get(), start, update, cancel)

    def send(mode):
        src, address = Path(output.get()), ftp.get()
        opts = dict(callback=update, cancel_event=cancel)
        if mode in ('ftp', 'vpk'):
            opts['lang'] = lang.get()
        unit = t('data bytes sent', 'octets de données envoyés')
        if mode in ('ftp', 'vpk') and not address:
            log.insert('end', t('Enter the VitaShell IP', 'Saisissez l’adresse IP de VitaShell') + '\n')
            return
        if mode == 'vpk':
            path = filedialog.askopenfilename(filetypes=[('VPK', '*.vpk')])
            if path:
                start(lambda: transfer.ftp(src, address, path, **opts)['path'])
        elif mode == 'ftp':
            start(lambda: f"{transfer.ftp(src, address, **opts)['bytes']} {unit}")
        else:
            mount = target.get() or 'auto'
            start(lambda: f"{transfer.local(src, mount, **opts)['bytes']} {unit}")

    def open_output():
        path = Path(output.get()).expanduser()
        if not path.is_dir():
            log.insert('end', t('Folder missing', 'Dossier absent') + '\n')
        elif os.name == 'nt':
            os.startfile(path)
        else:
            subprocess.Popen(['open' if sys.platform == 'darwin' else 'xdg-open', str(path)])

    def build():
        nonlocal info, log, bar, stop
        for widget in root.winfo_children():
            widget.destroy()
        controls.clear()
        panel = ttk.Frame(root, padding=16)
        panel.grid(sticky='ew')
        panel.columnconfigure(1, weight=1)

        def field(row, label, variable, pick=False):
            ttk.Label(panel, text=label).grid(row=row, column=0, sticky='w', padx=4)
            entry = ttk.Entry(panel, textvariable=variable)
            controls.append(entry)
            entry.grid(row=row, column=1, columnspan=1 if pick else 2, sticky='ew', pady=3)
            if pick:
                button(row, 2, '…', lambda: browse(variable))

        def button(row, col, label, command):
            b = ttk.Button(panel, text=label, command=command)
            b.grid(row=row, column=col, padx=4, pady=3, sticky='ew')
            controls.append(b)
            return b

        button(0, 0, '1   ' + t('Detect PC game', 'Détecter le jeu PC'), inspect)
        language = ttk.Combobox(panel, values=('en', 'fr'), state='readonly', textvariable=lang, width=5)
        language.bind('<<ComboboxSelected>>', lambda e: build())
        language.grid(row=0, column=2)
        controls.append(language)
        field(1, 'Mirror’s Edge', game, True)
        info = ttk.Label(panel, wraplength=565)
        info.grid(row=2, columnspan=3, sticky='w', pady=4)
        toggle = ttk.Checkbutton(panel, variable=tutorial, command=build, text=t(
            'Update tutorial only (~95 MB) • v0.0.3 / v0.0.4', 'Mettre à jour le tutoriel seul (~95 Mo) • v0.0.3 / v0.0.4'))
        toggle.grid(row=3, columnspan=3, sticky='w', pady=4)
        controls.append(toggle)
        if tutorial.get():
            ttk.Label(panel, wraplength=560, text=t(
                'Close the game. Allow 2 GB on the PC and at least 220 MB at the destination. '
                'Choose the existing installation. Keep the connection open until Done.',
                'Fermez le jeu. Prévoyez 2 Go sur le PC et au moins 220 Mo à destination. '
                'Choisissez l’installation existante. Restez connecté jusqu’à « Terminé ».'
            )).grid(row=4, columnspan=3, sticky='w', pady=6)
            choices = ttk.Frame(panel)
            choices.grid(row=5, columnspan=3, sticky='w')
            for key, label in [('pc', t('PC copy', 'Copie PC')), ('usb', t('USB / card', 'USB / carte')), ('ftp', 'FTP')]:
                choice = ttk.Radiobutton(choices, variable=mode, value=key, text=label, command=build)
                choice.pack(side='left', padx=8)
                controls.append(choice)
            if mode.get() == 'ftp':
                field(6, 'VitaShell (IP:1337)', ftp)
            elif mode.get() == 'usb':
                field(6, t('Drive or folder', 'Lecteur ou dossier'), target, True)
            else:
                field(6, 'Installation', output, True)
        else:
            field(4, t('Text', 'Textes') + ' (INT,FRA)', texts)
            field(5, t('Voice', 'Voix') + ' (INT,FRA)', voices)
            field(6, t('Chapters', 'Chapitres') + ' (base, sp02… / all)', chapters)
            field(8, t('Output', 'Sortie'), output, True)
        field(7, t('Conversion tools', 'Outils de conversion'), tools, True)
        action = t('Update tutorial', 'Mettre à jour le tutoriel') if tutorial.get() else t('Prepare', 'Préparer')
        button(9, 0, '2   ' + action, prepare)
        bar = ttk.Progressbar(panel)
        bar.grid(row=9, column=1, sticky='ew')
        stop = button(9, 2, t('Cancel', 'Annuler'), cancel.set)
        controls.remove(stop)
        stop.state(['disabled'])
        log = tk.Text(panel, height=6, width=56, wrap='word')
        log.grid(row=10, columnspan=3, sticky='ew', pady=6)
        if tutorial.get():
            inspect()
            return
        field(11, '3   VitaShell USB', target, True)
        button(12, 0, t('Send USB', 'Envoyer en USB'), lambda: send('usb'))
        button(12, 1, t('Open output folder', 'Ouvrir le dossier de sortie'), open_output)
        field(13, 'FTP (IP:1337)', ftp)
        button(14, 0, t('Send data via FTP', 'Données par FTP'), lambda: send('ftp'))
        button(14, 1, t('Send VPK only', 'Envoyer le VPK seul'), lambda: send('vpk'))
        button(15, 1, t('Shrink existing data (~20 GB saved)', 'Réduire les données existantes (~20 Go gagnés)'),
               shrink)
        ttk.Label(panel, text=t('Use Output above', 'Utilise le dossier de sortie')).grid(row=15, column=0)
        space = ttk.Label(panel)
        space.grid(row=16, columnspan=3, sticky='w')

        def update_space(*_):
            space.configure(text=space_label(*detect.space_estimate(chapters.get()), lang.get()))

        token = chapters.trace_add('write', update_space)
        space.bind('<Destroy>', lambda _: chapters.trace_remove('write', token))
        update_space()
        inspect()

    controls = []
    info = log = bar = stop = None
    build()
    tick()
    root.protocol('WM_DELETE_WINDOW', lambda: cancel.set() if busy else root.destroy())
    if sys.platform == 'darwin':
        # Quit from the app menu or Terminal on the next Tk event loop tick.
        root.createcommand('tk::mac::Quit', request_close)
        previous = signal.signal(signal.SIGTERM, request_close)
    try:
        root.mainloop()
    finally:
        if sys.platform == 'darwin':
            signal.signal(signal.SIGTERM, previous)
    return True
