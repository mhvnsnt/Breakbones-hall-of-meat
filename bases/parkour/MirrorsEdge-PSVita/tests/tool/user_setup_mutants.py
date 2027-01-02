"""Inject one fault in memory at a time. Require a failed assertion, then a clean pass."""
import inspect
import io
import textwrap
import unittest
from unittest.mock import patch

from test_user_setup import Setup, app, detect, transfer
from test_user_setup_tutorial import Tutorial
from tools.user_setup import tutorial, tutorial_scene
from tools.user_setup import manifest, recipe
import install

MUTANTS = [
    ('disk_listing', tutorial.Disk, 'listing', 'if not apple_double(p)', ''),
    ('disk_listing', tutorial.Disk, 'listing', 'if not apple_double(p)', "if not p.name.startswith('.')"),
    ('disk_cleanup', tutorial.Disk, 'rmdir', 'path.unlink(missing_ok=True)', 'pass'),
    ('disk_resume', tutorial, 'publish', 'recover(store, lang)', 'pass'),
    ('disk_listing', tutorial.Disk, 'listing', 'if not apple_double(p)', "if not p.name.startswith('._')"),
    ('disk_manifest', manifest, 'desktop_file', ' or apple_double(path)', ''),
    ('disk_transfer', transfer, 'created_on_disk', 'not existed and ', ''),
    ('disk_transfer', transfer, 'copy', 'created_on_disk(target), ', ''),
    ('tutorial_ftp', tutorial.Remote, 'space', 'except ftplib.error_perm:\n        return',
     'except ftplib.error_perm:\n        raise'),
    ('tutorial_ftp_readback', tutorial.Remote, 'put', 'or self.sha(name) != sha', ''),
    ('tutorial_invalid_receipt', tutorial, 'metadata',
     'if stamp and store.read(RECEIPT) != transfer.receipt_bytes(raw, files):', 'if False:'),
    ('tutorial_pending_shrink', tutorial, 'destination', "if any(n.startswith('.shrink-') for n in top):", 'if False:'),
    ('tutorial_refresh_pack', transfer, 'refresh_pack', 'todo.append(pack)', 'pass'),
    ('tutorial_resume_pack', transfer, 'refresh_pack', 'files if incomplete else todo', 'todo'),
    ('tutorial_future_texture', tutorial, 'publish', 'store.path(name).stat().st_mtime_ns <= time.time_ns()', 'True'),
    ('tutorial_clock', tutorial, 'publish',
     "if any(store.path(n).stat().st_mtime_ns > stamp for n in sources if n.endswith('.vtex')):", 'if False:'),
    ('tutorial_prune_hash', transfer, 'prune_textures', 'if actual != previous[name]:', 'if False:'),
    ('tutorial_pack_offset', tutorial_scene, 'verify_pack', 'offset != cursor or ', ''),
    ('tutorial_lod_magic', tutorial_scene, 'verify_scene',
     "sidecar[:8] not in (b'VSL1\\1\\0\\0\\0', b'VSL2\\2\\0\\0\\0')", 'False'),
    ('tutorial_ftp', transfer.Vita, 'folder', "'/' + path.lstrip('/')", 'path'),
    ('tutorial_ftp', transfer.Vita, 'remove', "'200', '226', '250'", "'200', '250'"),
    ('tutorial_pc', transfer.Vita, 'move', 'self.remove(dst)', 'pass'),
    ('tutorial_failure', tutorial_scene, 'verify_scene', 'or sidecar[8:40].hex() != hashes[SCENE]', ''),
    ('tutorial_readback', tutorial, 'publish', 'if store.sha(name) != sha:', 'if False:'),
    ('tutorial_resume', tutorial, 'rollback', 'store.move(restore[name], name)',
     'store.move(restore[name], name)\n        if name.endswith(".vsc"): store.remove(name); continue'),
    ('tutorial_links', tutorial.Disk, 'path', 'or path.stat().st_nlink != 1', ''),
    ('tutorial_save', tutorial, 'existing', 'protected(p) or ', ''),
    ('tutorial_pack', tutorial_scene, 'verify_pack', "magic != b'VTP1' or ", ''),
    ('tutorial_backup', tutorial, 'publish', 'if store.sha(backup) != old[name]:', 'if False:'),
    ('tutorial_copy', tutorial.Disk, 'put', 'if card.sha256(path) != sha:', 'if False:'),
    ('tutorial_flush', tutorial.Disk, 'put', 'os.fsync(dst.fileno())', 'pass'),
    ('tutorial_restore_hash', tutorial, 'rollback', 'if store.sha(restore.get(name, name)) != expected:', 'if False:'),
    ('tutorial_cancel', tutorial, 'publish', 'check()\n        store.remove(journal)', 'store.remove(journal)'),
    ('tutorial_old', tutorial_scene, 'verify_scene',
     "if not rows or rows[0] != 'material\\tflags\\ttexture\\trule' or not baked or not baked <= set(names):", 'if False:'),
    ('tutorial_missing', tutorial_scene, 'verify_pack',
     'if not size or not texture.is_file() or texture.stat().st_size != size:', 'if False:'),
    ('tutorial_size', tutorial_scene, 'verify_pack', ' or texture.stat().st_size != size', ''),
    ('tutorial_manifest', tutorial, 'publish', 'metadata(store, stage.parent, sources, new, lang)', 'pass'),
    ('tutorial_recover_first', tutorial, 'publish', 'recover(store, lang)', 'destination(store, lang)'),
    ('tutorial_complete', tutorial, 'publish', 'previous = destination(store, lang)',
     'previous = {p for p in destination(store, lang) if not p.endswith("obsolete.vtex")}'),
    ('tutorial_space', tutorial, 'publish', 'store.space(max(CARD_BYTES, 2 * total + 24_000_000), lang)', 'pass'),
    ('version', detect, 'validate', 'summary = me_unpack.Summary(f)',
     'try:\n                    summary = me_unpack.Summary(f)\n'
     '                except ValueError as exc:\n'
     '                    if "unsupported version" in str(exc): continue\n'
     '                    raise'),
    ('profile', manifest, 'protected', 'return part.casefold() in PROTECTED',
     'if part.casefold() == "profile.sav": return False\n    return part.casefold() in PROTECTED'),
    ('readback', transfer, 'local', 'if card.sha256(target) != files[name]:', 'if False:'),
    ('vdf', detect, 'libraries', "row.get('path')", "row.get('missing')"),
    ('difference', transfer, 'local', 'if not target.is_file() or card.sha256(target) != files[name]:', 'if True:'),
    ('vpk', transfer, 'validate_vpk', "check_title(archive.read('sce_sys/param.sfo'))", "pass"),
    ('shrink_manifest', install, 'loader_order', 'if not zone:', 'if True:'),
    ('once_conflict', manifest, 'retained', 'shipped(files,', 'shipped(dict.fromkeys(files),'),
    ('shrink_manifest', transfer, 'shrink', 'write_manifest(stage, kept, sizes)', 'write_manifest(stage, files, sizes)'),
    ('shrink_confirmation', app, 'request_shrink', 'if messagebox.askyesno', 'if not messagebox.askyesno'),
    ('shrink_interrupted', transfer, 'shrink', 'if dry_run:', 'if False:'),
    ('shrink_recovery_preserves_unknown', transfer, 'recover', 'digest(backup) != files[name]', 'False'),
    ('upgrade_usb', transfer, 'prune_previous', 'delete(name)', 'pass'),
    ('upgrade_changed', transfer, 'prune_previous', 'actual != expected', 'False'),
    ('upgrade_ftp', transfer, 'prune_previous', 'keeper not in verified', 'False'),
    ('training_stand', recipe, 'training_stand', 'if not target.exists():', 'if True:'),
    ('training_stand', recipe, 'training_stand', 'digest(target) != digest(source)', 'False'),
    ('training_missing', recipe, 'training_stand', "raise ValueError(f'Missing", "return ValueError(f'Missing"),
    ('training_shrink', manifest, 'retained', 'for name in names}', "for name in names if not name.endswith('.van')}"),
    ('training_shrink', transfer, 'shrink', 'finish_stage(stage, backups)',
     "finish_stage(stage, backups)\n    (folder / 'sp00/characters/celeste-stand.van').unlink()"),
    ('shrink_bad_hash', manifest, 'hash_mismatch', 'verify --output <root>', 'check files'),
    ('upgrade_changed', transfer, 'prune_previous', 'raise hash_mismatch(name)', 'raise hash_mismatch(keeper)'),
    ('upgrade_ftp', transfer, 'prune_previous', 'raise hash_mismatch(keeper)', 'raise hash_mismatch(name)'),
]


def run(test):
    output = io.StringIO()
    case = Tutorial if test.startswith('tutorial_') else Setup
    result = unittest.TextTestRunner(stream=output).run(case('test_' + test))
    if result.errors or result.skipped or result.testsRun != 1:
        raise RuntimeError(output.getvalue())
    return result.wasSuccessful()


def main():
    for test, module, name, old, new in MUTANTS:
        original = getattr(module, name)
        source = textwrap.dedent(inspect.getsource(original))
        if source.count(old) != 1:
            raise RuntimeError(f'{test} — stale mutation')
        namespace = vars(inspect.getmodule(original)).copy()
        exec(compile(source.replace(old, new), f'<mutant {test}>', 'exec'), namespace)
        with patch.object(module, name, namespace[name]):
            if run(test):
                raise RuntimeError(f'{test} — survived')
        print('RED', test, name)
    for test, _, name, *_ in MUTANTS:
        if not run(test):
            raise RuntimeError(f'{test} — baseline failed')
        print('GREEN', test, name)
    print(f'{len(MUTANTS)}/{len(MUTANTS)} RED then GREEN')


if __name__ == '__main__':
    main()
