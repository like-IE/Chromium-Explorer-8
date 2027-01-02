"""Offline checks for the checkout guards and CE8 staging boundary."""
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'supermium'))
import build


class BuildTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.src = self.root / 'src'
        (self.src / '.git').mkdir(parents=True)
        self.out = self.src / 'out' / 'CE8'
        override = patch.multiple(build, CHECKOUT=self.root, SRC=self.src, OUT=self.out)
        override.start()
        self.addCleanup(override.stop)

    def test_fresh_checkout_receives_tools_during_sync(self):
        events = []
        with patch.object(sys, 'argv', ['build.py', 'sync']), \
                patch.object(build, 'configure'), patch.object(build, 'verify_tree'), \
                patch.object(build, 'sync_dependencies', side_effect=lambda j: events.append('sync')), \
                patch.object(build, 'check_tools', side_effect=lambda: events.append('tools')), \
                patch.object(build, 'check_dependencies', side_effect=lambda: events.append('deps')):
            build.main()
        self.assertEqual(events, ['sync', 'tools', 'deps'])

    @patch.object(build, 'ensure_observer_policy')
    @patch.object(build, 'ensure_dwrite_fake')
    def test_gen_adds_icon_headers_before_gn_once(self, _fake, _observer):
        gfx = self.src / 'ui/gfx/BUILD.gn'
        gfx.parent.mkdir(parents=True)
        paint = b'    public_deps += [ "//cc/paint" ]'
        harfbuzz = b'    deps += [ "//third_party/harfbuzz-ng" ]'
        other = b'\nsource_set("other") {\n' + harfbuzz + b'\n}\n'
        for nl in (b'\n', b'\r\n'):
            with self.subTest(newline=nl), patch.object(sys, 'argv', ['build.py', 'gen']), \
                    patch.multiple(build, configure=Mock(), verify_tree=Mock(), check_tools=Mock(),
                                   check_dependencies=Mock(), stage=Mock(), run=Mock()):
                gfx.write_bytes(paint + nl + harfbuzz + other)
                at_gen = []
                build.run.side_effect = lambda cmd: at_gen.append((cmd[:2], gfx.read_bytes()))
                build.main()
                with patch.object(Path, 'write_bytes', side_effect=AssertionError('redundant write')):
                    build.main()
                expected = nl.join([paint, b'    deps += [', b'      "//extensions/buildflags",',
                                    b'      "//third_party/harfbuzz-ng",',
                                    b'      "//third_party/widevine/cdm:buildflags",', b'    ]'])
                self.assertEqual(at_gen, [([build.GN, 'gen'], expected + other)] * 2)

    def test_gfx_patch_rejects_unexpected_or_ambiguous_input(self):
        gfx = self.src / 'ui/gfx/BUILD.gn'
        gfx.parent.mkdir(parents=True)
        paint = b'    public_deps += [ "//cc/paint" ]\n'
        for original in (paint + b'    deps += [ "//local" ]\n',
                         (paint + b'    deps += [ "//third_party/harfbuzz-ng" ]\n') * 2):
            gfx.write_bytes(original)
            with self.assertRaisesRegex(SystemExit, '//ui/gfx'):
                build.ensure_gfx_buildflags()
            self.assertEqual(gfx.read_bytes(), original)

    def dwrite_fixture(self, nl=b'\n'):
        root = self.src / 'content/test'
        root.mkdir(parents=True, exist_ok=True)
        header = root / 'dwrite_font_fake_sender_win.h'
        source = header.with_suffix('.cc')
        blobs = {
            header: b'  void MatchUniqueFont(MatchUniqueFontCallback callback) override;\n',
            source: (b'#include "base/strings/string_util.h"\n'
                     b'  message_types_.push_back(MessageType::kMapCharacters);\n'
                     b'  auto name = fonts_[0].font_name();\n'
                     b'void FakeFontCollection::MatchUniqueFont(MatchUniqueFontCallback callback) {}\n'
                     b'void Fallback(FallbackFamilyAndStyleForCodepointCallback callback) {}\n'),
        }
        for file, data in blobs.items():
            file.write_bytes(data.replace(b'\n', nl))

        def read_blob(command, cwd):
            self.assertEqual(command[:3], [build.GIT, 'cat-file', 'blob'])
            self.assertEqual(cwd, self.src)
            revision, name = command[3].split(':')
            self.assertEqual(revision, build.REVISION)
            return blobs[cwd / name]
        return header, source, blobs, read_blob

    def test_dwrite_callbacks_ready_before_gn_and_repeated_gen_is_read_only(self):
        for nl in (b'\n', b'\r\n'):
            header, source, _, read_blob = self.dwrite_fixture(nl)

            def check_gen(cmd):
                self.assertEqual(cmd[:2], [build.GN, 'gen'])
                h, cc = header.read_bytes(), source.read_bytes()
                for data in (h, cc):
                    self.assertEqual(data, nl.join(data.splitlines()) + nl)
                for method in (b'GetUniqueFontLookupMode', b'GetUniqueNameLookupTableIfAvailable',
                               b'GetUniqueNameLookupTable'):
                    self.assertEqual(h.count(b'void ' + method + b'('), 1)
                    self.assertEqual(h.count(method + b'Callback callback) override;'), 1)
                    self.assertEqual(cc.count(b'FakeFontCollection::' + method + b'('), 1)
                for result in (b'blink::mojom::UniqueFontLookupMode::kSingleLookups',
                               b'false, base::ReadOnlySharedMemoryRegion()',
                               b'base::ReadOnlySharedMemoryRegion()', b'base::File(), 0',
                               b'blink::mojom::FallbackFamilyAndStyle::New("", 0, 0, 0)'):
                    self.assertEqual(cc.count(b'std::move(callback).Run(' + result + b');'), 1)
                guard = cc.index(b'if (fonts_.empty() || text.empty())')
                before_access = cc[guard:cc.index(b'fonts_[0]')]
                self.assertIn(b'UINT32_MAX, u"", text.size()', before_access)
                self.assertIn(b'return;', before_access)

            with self.subTest(newline=nl), patch.object(sys, 'argv', ['build.py', 'gen']), \
                    patch.object(build.subprocess, 'check_output', side_effect=read_blob), \
                    patch.multiple(build, configure=Mock(), verify_tree=Mock(), check_tools=Mock(),
                                   check_dependencies=Mock(), stage=Mock(), ensure_gfx_buildflags=Mock(),
                                   ensure_observer_policy=Mock(), run=Mock(side_effect=check_gen)):
                build.main()
                with patch.object(Path, 'write_bytes', side_effect=AssertionError('redundant write')):
                    build.main()
                self.assertEqual(build.run.call_count, 2)

    def test_dwrite_refuses_local_edits_or_changed_anchors_before_writing_either_file(self):
        for problem in ('header', 'source', 'missing', 'duplicate', 'mixed', 'patched'):
            header, source, blobs, read_blob = self.dwrite_fixture()
            with self.subTest(problem=problem), \
                    patch.object(build.subprocess, 'check_output', side_effect=read_blob):
                if problem in ('missing', 'duplicate'):
                    blobs[source] *= 0 if problem == 'missing' else 2
                    source.write_bytes(blobs[source])
                elif problem == 'mixed':
                    source.write_bytes(blobs[source].replace(b'\n', b'\r\n', 1))
                else:
                    if problem == 'patched':
                        build.ensure_dwrite_fake()
                    path = header if problem == 'header' else source
                    path.write_bytes(path.read_bytes() + b'// local edit\n')
                original = [header.read_bytes(), source.read_bytes()]
                with self.assertRaisesRegex(SystemExit, 'Unexpected DWrite fake'):
                    build.ensure_dwrite_fake()
                self.assertEqual([header.read_bytes(), source.read_bytes()], original)

    def test_blink_disallows_reentrancy_before_gn_and_keeps_existing_only(self):
        name = 'third_party/blink/renderer/platform/scheduler/public/frame_or_worker_scheduler.h'
        header = self.src / name
        header.parent.mkdir(parents=True)
        original = (b'base::ObserverList<LifecycleObserverHandle,\n'
                    b'    /*check_empty=*/false,\n'
                    b'    base::ObserverListReentrancyPolicy::kDisallowReentrancy>\n'
                    b'    lifecycle_observers_{base::ObserverListPolicy::EXISTING_ONLY};\n')
        expected = original.replace(b'base::ObserverListReentrancyPolicy::kDisallowReentrancy',
                                    b'/*allow_reentrancy=*/false')
        for nl in (b'\n', b'\r\n'):
            def check_gen(cmd):
                self.assertEqual(cmd[:2], [build.GN, 'gen'])
                self.assertEqual(header.read_bytes(), expected.replace(b'\n', nl))

            header.write_bytes(original.replace(b'\n', nl))
            with self.subTest(newline=nl), patch.object(sys, 'argv', ['build.py', 'gen']), \
                    patch.object(build.subprocess, 'check_output', return_value=original) as read, \
                    patch.multiple(build, configure=Mock(), verify_tree=Mock(), check_tools=Mock(),
                                   check_dependencies=Mock(), stage=Mock(), ensure_gfx_buildflags=Mock(),
                                   ensure_dwrite_fake=Mock(), run=Mock(side_effect=check_gen)):
                build.main()
                read.assert_called_once_with([build.GIT, 'cat-file', 'blob', build.REVISION + ':' + name],
                                             cwd=self.src)
                with patch.object(Path, 'write_bytes', side_effect=AssertionError('redundant write')):
                    build.main()
                self.assertEqual(build.run.call_count, 2)

    def test_observer_policy_refuses_drift_or_ambiguous_policy(self):
        path = self.src / 'third_party/blink/renderer/platform/scheduler/public/frame_or_worker_scheduler.h'
        path.parent.mkdir(parents=True)
        original = b'base::ObserverListReentrancyPolicy::kDisallowReentrancy>\n'
        for blob, data in ((original, original + b'// local\n'), (original * 2, original * 2),
                           (b'other', b'other'), (original, b'/*allow_reentrancy=*/true>\n')):
            path.write_bytes(data)
            with patch.object(build.subprocess, 'check_output', return_value=blob), \
                    self.assertRaisesRegex(SystemExit, 'Unexpected ObserverList'):
                build.ensure_observer_policy()
            self.assertEqual(path.read_bytes(), data)

    def test_compile_only_uses_checked_graph_and_propagates_job_count(self):
        self.out.mkdir(parents=True)
        with patch.object(sys, 'argv', ['build.py', 'compile', '-j', '3']), \
                patch.dict(os.environ, CE8_NINJA_JOBS='3'), \
                patch.multiple(build, configure=Mock(), verify_tree=Mock(), check_tools=Mock(),
                               check_dependencies=Mock(), stage=Mock(), stage_abdm=Mock(),
                               stage_notices=Mock(), run=Mock()):
            for name in ('build.ninja', 'cexplore.runtime_deps', build.NOTICES):
                with self.assertRaisesRegex(SystemExit, 'Run the generate step first'):
                    build.main()
                build.run.assert_not_called()
                build.stage_abdm.assert_not_called()
                (self.out / name).touch()
            for name in ('cexplore.exe', 'ce8_engine.dll', 'content_shell.pak', 'icudtl.dat'):
                (self.out / name).touch()
            build.main()
            build.stage.assert_not_called()
            build.stage_abdm.assert_called_once_with()
            build.run.assert_called_once_with([build.NINJA, '-C', 'out/CE8', '-j', 3, 'ce8:cexplore'])
            build.stage_notices.assert_called_once_with()

    @patch.object(build, 'configure')
    @patch.object(build, 'verify_tree')
    @patch.object(build, 'check_tools')
    @patch.object(build, 'check_dependencies')
    @patch.object(build, 'stage')
    @patch.object(build, 'ensure_gfx_buildflags')
    @patch.object(build, 'ensure_dwrite_fake')
    @patch.object(build, 'ensure_observer_policy')
    @patch.object(build, 'stage_abdm')
    @patch.object(build, 'stage_notices')
    def test_job_limits(self, *_):
        self.out.mkdir(parents=True)
        for name in ('cexplore.exe', 'ce8_engine.dll', 'content_shell.pak', 'icudtl.dat',
                     'cexplore.runtime_deps'):
            (self.out / name).touch()
        with patch.dict(os.environ, {}), patch.object(os, 'cpu_count', return_value=4), \
                patch.object(build, 'run') as run, patch.object(build, 'sync_dependencies') as sync:
            os.environ.pop('CE8_NINJA_JOBS', None)
            for flags, expected in [([], 4), (['-j', '1'], 1)]:
                with patch.object(sys, 'argv', ['build.py', 'build', *flags]):
                    build.main()
                run.assert_called_with([build.NINJA, '-C', 'out/CE8', '-j', expected, 'ce8:cexplore'])

            # An already queued PowerShell process passes -j 2 to every step.
            os.environ['CE8_NINJA_JOBS'] = '4'
            with patch.object(sys, 'argv', ['build.py', 'sync', '-j', '2']):
                build.main()
            sync.assert_called_once_with(2)
            with patch.object(sys, 'argv', ['build.py', 'build', '-j', '2']):
                run.reset_mock()
                build.main()
                run.assert_called_with([build.NINJA, '-C', 'out/CE8', '-j', 4, 'ce8:cexplore'])
                run.reset_mock()
                for bad in ('0', '-1', 'invalid'):
                    os.environ['CE8_NINJA_JOBS'] = bad
                    with self.assertRaisesRegex(SystemExit, 'CE8_NINJA_JOBS'):
                        build.main()
                run.assert_not_called()

    def test_notices_for_custom_root_and_shipped_libraries(self):
        self.out.mkdir(parents=True)
        (self.out / 'build.ninja').touch()
        parser = Mock(NO='no', ADDITIONAL_PATHS=['v8', 'chrome/test'])
        blink = os.path.normpath('third_party/blink')
        parser.GetThirdPartyDepsFromGNDepsOutput.return_value = {blink}
        parser.LicenseError = ValueError
        def metadata(folder, *_args, **_kwargs):
            return ([{'Name': folder, 'Shipped': 'yes', 'License File': ['LICENSE']},
                     {'Name': 'test', 'Shipped': 'no', 'License File': []}], [])
        parser.ParseDir.side_effect = metadata
        parser.GenerateNoticeFilePlainText.return_value = 'notices'
        graph = str(self.src / blink / 'BUILD.gn')
        with patch.dict(sys.modules, licenses=parser), \
                patch.object(build, 'run', return_value='warning\n' + graph) as run:
            build.stage_notices()
            self.assertIn('--root-target=//ce8:cexplore', run.call_args.args[0])
            parser.GetThirdPartyDepsFromGNDepsOutput.assert_called_once_with(str(self.src), [graph])
            rows = parser.GenerateNoticeFilePlainText.call_args.args[0]
            self.assertEqual([row['Name'] for row in rows], [blink, 'v8'])
            self.assertEqual((self.out / build.NOTICES).read_text(), 'notices')

    def test_wrapped_libraries_use_actual_sources_and_keep_unknown_siblings(self):
        parser = Mock(NO='no', ADDITIONAL_PATHS=[])
        parser.LicenseError = ValueError
        blink = os.path.normpath('third_party/blink')
        parser.GetThirdPartyDepsFromGNDepsOutput.side_effect = lambda *_: {blink}
        parser.ParseDir.side_effect = lambda d, *_args, **_kw: (
            [{'Name': d, 'Shipped': 'yes', 'License File': ['LICENSE']}], [])
        dxc = self.src / 'third_party/dawn/third_party/gn/dxc/BUILD.gn'
        other = dxc.parents[1] / 'unreviewed/BUILD.gn'
        graph = [str(p) for p in (self.src / 'skia/BUILD.gn', dxc, dxc, other,
                                  self.src / 'buildtools/third_party/libc++/BUILD.gn',
                                  self.src / 'url/BUILD.gn', self.src / 'base/BUILD.gn',
                                  self.src / 'net/BUILD.gn')]
        for name in ('LICENSE.TXT', 'ThirdPartyNotices.txt'):
            path = self.src / build.DXC / name
            path.parent.mkdir(exist_ok=True, parents=True)
            path.touch()
            with self.assertRaisesRegex(SystemExit, 'DirectX Shader Compiler'):
                build.chromium_notices(parser, graph)
            path.write_bytes(b'notice')
        build.chromium_notices(parser, graph)
        parser.GetThirdPartyDepsFromGNDepsOutput.assert_called_with(str(self.src), [str(other)])
        rows = parser.GenerateNoticeFilePlainText.call_args.args[0]
        self.assertCountEqual([row['Name'] for row in rows],
                              [blink, os.path.normpath('third_party/skia'), 'DirectX Shader Compiler',
                               os.path.normpath('third_party/libc++'),
                               os.path.normpath('url/third_party/mozilla'),
                               os.path.normpath('base/third_party/nspr'),
                               os.path.normpath('net/third_party/mozilla_win')])

    def test_nested_sources_preserve_parent_licenses(self):
        parser = Mock(NO='no', ADDITIONAL_PATHS=['v8'])
        parser.LicenseError = ValueError
        parents = {os.path.normpath('third_party/' + d) for d in ('blink', 'angle', 'protobuf')}
        parser.GetThirdPartyDepsFromGNDepsOutput.side_effect = lambda *_: parents.copy()
        parser.ParseDir.side_effect = lambda d, *_args, **_kw: (
            [{'Name': d, 'Shipped': 'yes', 'License File': ['LICENSE']}], [])
        parser.GenerateNoticeFilePlainText.return_value = 'notices'
        graph = [str(self.src / path / 'BUILD.gn') for path in (*parents, 'v8', 'v8')]
        for notices in build.NESTED_NOTICES.values():
            for _, filename in notices:
                file = self.src / filename
                file.parent.mkdir(parents=True)
                file.write_text('notice')
        build.chromium_notices(parser, graph)
        parser.GetThirdPartyDepsFromGNDepsOutput.assert_called_once_with(str(self.src), graph)
        rows = parser.GenerateNoticeFilePlainText.call_args.args[0]
        self.assertCountEqual([row['Name'] for row in rows], [
            *parents, 'v8', 'rapidhash (V8)', 'SipHash (V8)', 'UTF-8 decoder (V8)', 'utf8_range',
            os.path.normpath('third_party/angle/src/common/third_party/xxhash')])
        (self.src / 'v8/third_party/siphash/LICENSE').write_bytes(b'')
        with self.assertRaisesRegex(SystemExit, 'SipHash'):
            build.chromium_notices(parser, graph)
        build.chromium_notices(parser, graph[:-2])
        rows = parser.GenerateNoticeFilePlainText.call_args.args[0]
        self.assertFalse(any('(V8)' in row['Name'] for row in rows))

    def test_incomplete_third_party_metadata_blocks_notices(self):
        parser = Mock(NO='no', ADDITIONAL_PATHS=[])
        parser.LicenseError = ValueError
        parser.GetThirdPartyDepsFromGNDepsOutput.return_value = set()
        with self.assertRaisesRegex(SystemExit, 'Blink'):
            build.chromium_notices(parser, [])
        parser.GetThirdPartyDepsFromGNDepsOutput.return_value = {os.path.normpath('third_party/blink')}
        parser.ParseDir.return_value = ([], ['Missing file'])
        with self.assertRaisesRegex(SystemExit, 'Incomplete license'):
            build.chromium_notices(parser, [])
        parser.ParseDir.side_effect = ValueError
        with self.assertRaisesRegex(SystemExit, 'Missing license'):
            build.chromium_notices(parser, [])
        parser.GenerateNoticeFilePlainText.assert_not_called()

    def test_reactor_preserves_swiftshader_and_includes_subzero_sources(self):
        parser = Mock(NO='no', ADDITIONAL_PATHS=[])
        parser.LicenseError = ValueError
        dirs = {os.path.normpath('third_party/' + d) for d in ('blink', 'swiftshader')}
        parser.GetThirdPartyDepsFromGNDepsOutput.return_value = dirs
        parser.ParseDir.side_effect = lambda d, *_args, **_kw: (
            [{'Name': d, 'Shipped': 'yes', 'License File': ['LICENSE']}], [])
        parser.GenerateNoticeFilePlainText.return_value = 'component notices'
        graph = [str(self.src / build.REACTOR)]
        deps = self.src / build.SWIFT_DEPS
        for folder in ('llvm-subzero', 'subzero'):
            path = deps / folder / 'LICENSE.TXT'
            path.parent.mkdir(parents=True)
            path.touch()
            with self.assertRaisesRegex(SystemExit, 'Missing license file.*Subzero'):
                build.chromium_notices(parser, graph)
            path.write_text('license')
        support = deps / 'llvm-subzero/lib/Support'
        support.mkdir(parents=True)
        with self.assertRaisesRegex(SystemExit, 'Missing OpenBSD'):
            build.chromium_notices(parser, graph)
        for name in ('regex_impl.h', 'regcomp.c', 'regstrlcpy.c'):
            path = support / name
            path.write_text('/* incomplete */')
            with self.assertRaisesRegex(SystemExit, 'Incomplete OpenBSD'):
                build.chromium_notices(parser, graph)
            path.write_text('/* OpenBSD Copyright THIS SOFTWARE ' + name + ' */\nsource body')
        text = build.chromium_notices(parser, graph)
        parser.GetThirdPartyDepsFromGNDepsOutput.assert_called_with(str(self.src), graph)
        rows = parser.GenerateNoticeFilePlainText.call_args.args[0]
        self.assertCountEqual([row['Name'] for row in rows], [*dirs, 'Subzero', 'LLVM (Subzero)'])
        self.assertIn('component notices', text)
        self.assertEqual(text.count('OpenBSD Copyright'), 3)
        self.assertNotIn('source body', text)
        with self.assertRaisesRegex(SystemExit, 'LLVM 10'):
            build.chromium_notices(parser, graph + [str(deps / 'llvm-10.0/BUILD.gn')])

    def test_catapult_viewer_includes_bundled_scripts_only_for_tracing(self):
        parser = Mock(NO='no', ADDITIONAL_PATHS=[])
        parser.LicenseError = ValueError
        parser.GetThirdPartyDepsFromGNDepsOutput.return_value = {os.path.normpath('third_party/blink')}
        parser.ParseDir.return_value = ([{'Name': 'Blink', 'Shipped': 'yes',
                                         'License File': ['LICENSE']}], [])
        parser.GenerateNoticeFilePlainText.return_value = 'component notices'
        viewer = self.src / build.CATAPULT / 'tracing/BUILD.gn'
        sibling = viewer.parents[1] / 'unreviewed/BUILD.gn'
        graph = [str(viewer), str(viewer), str(sibling)]
        for _, *paths in build.TRACE_NOTICES:
            for item in paths:
                path = self.src / item
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_text('license')
        deps = self.src / build.TRACE_DEPS
        rank = deps / 'mannwhitneyu/mannwhitneyu.js'
        rank.parent.mkdir()
        rank.write_text('source body')
        with self.assertRaisesRegex(SystemExit, 'Mann-Whitney'):
            build.chromium_notices(parser, graph)
        rank.write_text(' * The MIT License, Copyright (c) 2013 A\n'
                        ' * The MIT License, Copyright (c) 2014 B\nsource body')
        decoder = deps / 'jpeg-js/jpeg-js-decoder.js'
        decoder.write_text('source body')
        with self.assertRaisesRegex(SystemExit, 'JPEG decoder'):
            build.chromium_notices(parser, graph)
        decoder.write_text('/* Copyright 2011 notmasteryet\nApache License, Version 2.0 */\nsource body')
        text = build.chromium_notices(parser, graph)
        parser.GetThirdPartyDepsFromGNDepsOutput.assert_called_with(str(self.src), [str(sibling)])
        rows = parser.GenerateNoticeFilePlainText.call_args.args[0]
        self.assertCountEqual([r['Name'] for r in rows],
                              ['Blink', 'Catapult tracing', 'Polymer (Catapult)', 'D3 (Catapult)',
                               'gl-matrix (Catapult)', 'jpeg-js (Catapult)', 'JSZip (Catapult)',
                               'Oboe (Catapult)', 'Pako (Catapult)'])
        self.assertEqual(text.count('The MIT License, Copyright'), 2)
        self.assertIn('Permission is hereby granted', text)
        self.assertIn('JPEG decoder', text)
        self.assertNotIn('source body', text)
        (deps / 'gl-matrix/LICENSE.md').write_bytes(b'')
        with self.assertRaisesRegex(SystemExit, 'gl-matrix'):
            build.chromium_notices(parser, graph)

    def test_locked_checkout_blocks_all_writes(self):
        lock = self.src / '.git/index.lock'
        lock.touch()
        with patch.object(build, 'run') as run:
            for step in (build.stage, build.check_dependencies, lambda: build.sync_dependencies(2)):
                with self.assertRaisesRegex(SystemExit, 'existing checkout'):
                    step()
            run.assert_not_called()
        self.assertTrue(lock.is_file())
        self.assertFalse((self.root / '.gclient').exists())
        self.assertFalse((self.src / 'ce8').exists())

    def test_download_runtime_staging(self):
        with patch.object(build, 'CACHE', self.root):
            work = self.root / 'ce8-abdm/win7/abdm'
            with self.assertRaisesRegex(SystemExit, 'Missing ABDM'):
                build.stage_abdm()
            notices = (build.HERE.parent / 'abdm/THIRD-PARTY.txt').read_text(encoding='utf8')
            jars = []
            for line in notices.splitlines():
                if line.startswith(('Apache-2.0 ', 'MIT ')):
                    _, artifact, version = line.split(':')
                    jars.append(f'lib/{artifact}-{version}-' + 'a' * 32 + '.jar')
            for name in ('lib/ce8-worker.jar', 'lib/abdm-core.jar', 'lib/LICENSE-ABDM',
                         'jre/bin/java.exe', 'jre/lib/modules', 'jre/release',
                         'jre/legal/java.base/LICENSE', *jars):
                path = work / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(b'test')
            build.stage_abdm()
            for name in ('lib/ce8-worker.jar', 'lib/abdm-core.jar', 'lib/LICENSE-ABDM', 'jre/bin/java.exe'):
                self.assertEqual((self.out / 'abdm' / name).read_bytes(), b'test')
            self.assertTrue((self.out / 'abdm/FILES.sha256').is_file())
            (self.out / 'abdm/lib/old.jar').touch()
            with self.assertRaisesRegex(SystemExit, 'Stale ABDM'):
                build.stage_abdm()

    def test_sparse_or_incomplete(self):
        with patch.object(build, 'run', return_value='true'):
            with self.assertRaisesRegex(SystemExit, 'sparse-checkout'):
                build.stage()
        with patch.object(build, 'run', return_value='false'):
            with self.assertRaisesRegex(SystemExit, 'base/BUILD.gn'):
                build.stage()

    def test_client_is_unmanaged(self):
        build.client_config()
        config = self.root / '.gclient'
        original = config.read_text(encoding='utf8')
        for broken in (original.replace('"managed": False', '"managed": True'),
                       original.replace('win32ss/', 'another/'),
                       original + '\nhooks = []\n'):
            config.write_text(broken, encoding='utf8')
            with self.assertRaises(SystemExit):
                build.client_config()
            self.assertEqual(config.read_text(encoding='utf8'), broken)

    def test_dawn_must_match_deps(self):
        pins = {'v8': 'a' * 40, 'third_party/angle': 'b' * 40,
                'third_party/skia': 'c' * 40, 'third_party/dawn': 'd' * 40}
        deps = self.src / 'DEPS'
        with deps.open('w', encoding='ascii') as out:
            for path, pin in pins.items():
                (self.src / path / '.git').mkdir(parents=True)
                (self.src / path / 'BUILD.gn').touch()
                out.write(f"  '{Path(path).name}_revision': '{pin}',\n")
        with patch.object(build, 'run', side_effect=list(pins.values())):
            self.assertEqual(build.check_revisions()['third_party/dawn'], 'd' * 40)
        wrong = dict(pins)
        wrong['third_party/dawn'] = 'e' * 40
        with patch.object(build, 'run', side_effect=list(wrong.values())):
            with self.assertRaisesRegex(SystemExit, 'third_party/dawn'):
                build.check_revisions()
        deps.write_text(deps.read_text().replace('dawn_revision', 'other'), encoding='ascii')
        with patch.object(build, 'run', side_effect=list(pins.values())):
            with self.assertRaisesRegex(SystemExit, 'dawn_revision'):
                build.check_revisions()

    def test_shallow_version_outputs(self):
        pins = {'.': build.REVISION, 'third_party/skia': 'c' * 40, 'third_party/dawn': 'd' * 40}
        outputs = {
            'build/util/LASTCHANGE': f'LASTCHANGE={build.REVISION}\nLASTCHANGE_YEAR=2024\n',
            'build/util/LASTCHANGE.committime': '1704067200',
            'gpu/config/gpu_lists_version.h': f'#define GPU_LISTS_VERSION "{build.REVISION}"',
            'skia/ext/skia_commit_hash.h': '#define SKIA_COMMIT_HASH "' + 'c' * 40 + '"',
            'gpu/webgpu/dawn_commit_hash.h': '#define DAWN_COMMIT_HASH "' + 'd' * 40 + '"',
            'gpu/webgpu/DAWN_VERSION': 'd' * 40,
        }
        for name, content in outputs.items():
            file = self.src / name
            file.parent.mkdir(parents=True, exist_ok=True)
            file.write_text(content, encoding='ascii')
        with patch.object(build, 'run', return_value='1704067200') as run:
            build.update_versions(pins)
            calls = [call.args[0] for call in run.call_args_list
                     if call.args[0][0] == sys.executable]
            self.assertEqual([args[args.index('-s') + 1] for args in calls], list(pins))
            for args in calls:
                self.assertIn('--filter=.*', args)
                self.assertIn('--revision-id-only', args)
            self.assertIn('build/util/LASTCHANGE', calls[0])
            self.assertIn('gpu/webgpu/DAWN_VERSION', calls[2])

            for name, content in outputs.items():
                with self.subTest(name=name):
                    file = self.src / name
                    bad = content.replace(build.REVISION, '0' * 40).replace('c' * 40, '0' * 40)
                    bad = bad.replace('d' * 40, '0' * 40).replace('1704067200', '0')
                    file.write_text(bad, encoding='ascii')
                    with self.assertRaisesRegex(SystemExit, 'Stale'):
                        build.check_versions(pins)
                    file.write_text(content, encoding='ascii')
            (self.src / 'gpu/webgpu/DAWN_VERSION').write_text('', encoding='ascii')
            with self.assertRaisesRegex(SystemExit, 'DAWN_VERSION'):
                build.update_versions(pins)

    @patch.object(build, 'require_checkout')
    def test_generated_directory_only(self, _):
        folder = self.src / 'ce8'
        folder.mkdir()
        with self.assertRaisesRegex(SystemExit, 'Refusing to overwrite'):
            build.stage()
        self.assertFalse(self.out.exists())

    @patch.object(build, 'require_checkout')
    def test_staging_preserves_args_and_excludes_cef(self, _):
        self.out.mkdir(parents=True)
        args = self.out / 'args.gn'
        args.write_text('symbol_level = 1\n', encoding='ascii')
        build.stage()
        generated = self.src / 'ce8'
        for name in ('BUILD.gn', 'engine.cc', 'page.cc', 'permissions.h', 'download_delegate.cc',
                     'download_dialog.cc', 'abdm_process.cc', 'download_session.cc',
                     'sandbox.cc', 'sandbox_startup.h', 'src/engine.h', 'src/main.cpp'):
            self.assertTrue((generated / name).is_file(), name)
        self.assertFalse((generated / 'src/cef_engine.cpp').exists())
        self.assertTrue((self.out / 'icons/ce.png').is_file())
        self.assertEqual(args.read_text(encoding='ascii'), 'symbol_level = 1\n')


if __name__ == '__main__':
    os.environ['TEMP'] = os.environ['TMP'] = str(build.CACHE)
    unittest.main()
