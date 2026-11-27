#!/usr/bin/env python3
"""Real-reader export/provenance and optional actual-browser interaction checks."""
from contextlib import redirect_stderr, redirect_stdout
from copy import deepcopy
from html.parser import HTMLParser
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import reach_journey
import reach_journey_html
from reach_journey_contract import checkpoint_samples, session_bytes


class Document(HTMLParser):
    def __init__(self, html):
        super().__init__()
        self.scripts = []
        self.payload = ""
        self.in_data = False
        self.feed(html)

    def handle_starttag(self, tag, attributes):
        if tag == "script":
            attrs = dict(attributes)
            self.scripts.append(attrs)
            self.in_data = attrs.get("id") == "review-data"

    def handle_endtag(self, tag):
        if tag == "script":
            self.in_data = False

    def handle_data(self, data):
        if self.in_data:
            self.payload += data


def full_samples():
    samples = checkpoint_samples()
    # All forty first visits/twenty pairs/twelve landmarks, then enough actual
    # observed time for all three gates: the complete 75-bookmark envelope.
    while len(samples) < 330:
        samples.append({**samples[-1], "time": 100 + len(samples) / 16})
    return samples


class HtmlReviewContract(unittest.TestCase):
    def setUp(self):
        parent = ROOT / "build/contract-reach-html"
        parent.mkdir(parents=True, exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(dir=parent)
        self.addCleanup(self.temp.cleanup)
        self.base = Path(self.temp.name)
        self.recording = self.base / "session.mdojoxr"
        self.recording.write_bytes(session_bytes(full_samples()))

    def journey(self):
        return reach_journey.read_journey(self.recording)

    def invoke(self, *args):
        stdout, stderr = io.StringIO(), io.StringIO()
        with redirect_stdout(stdout), redirect_stderr(stderr):
            code = reach_journey.main([str(self.recording), *map(str, args)])
        return code, stdout.getvalue(), stderr.getvalue()

    def test_projection_has_all_bounded_source_bookmarks_and_independent_copies(self):
        journey = self.journey()
        before = deepcopy(journey)
        data = reach_journey_html.review_data(journey)
        self.assertEqual(data['intervalSchema'], 'mdojoxr.reachReviewInterval.v1')
        self.assertEqual(data['reflectionSchema'], 'mdojoxr.reachReviewReflection.v1')
        self.assertEqual(data['maximumNoteLength'], 1000)
        self.assertEqual(data['notebookSchema'], 'mdojoxr.reachReviewNotebook.v1')
        self.assertEqual(data['maximumReflections'], 6)
        self.assertEqual(data['maximumNotebookBytes'], 64 * 1024)
        self.assertEqual(len(data["events"]), reach_journey_html.MAX_EVENTS)
        self.assertEqual({kind: sum(event["kind"] == kind for event in data["events"])
                          for kind in reach_journey_html.KINDS},
                         {"first-visit": 40, "mirror-complete": 20,
                          "coverage-checkpoint": 12, "observation-gate": 3})
        expected = [(str(visit["frameIndex"]), visit["elapsedSeconds"], visit["sourceTimeSeconds"])
                    for visit in journey["firstVisits"]]
        self.assertCountEqual([(event["frameIndex"], event["elapsedSeconds"], event["sourceTimeSeconds"])
                               for event in data["events"] if event["kind"] == "first-visit"], expected)
        for pair in journey["mirroredMilestones"]["milestones"]:
            self.assertTrue(any(event["kind"] == "mirror-complete" and
                                event["frameIndex"] == str(pair["completedFrameIndex"]) and
                                event["sourceTimeSeconds"] == pair["completedSourceTimeSeconds"]
                                for event in data["events"]))
        self.assertEqual([event["elapsedSeconds"] for event in data["events"]],
                         sorted(event["elapsedSeconds"] for event in data["events"]))
        self.assertEqual(journey, before)
        data["events"][0]["label"] = "changed"
        data["visitedRegions"]["left"] = 0
        self.assertEqual(journey, before)
        self.assertEqual(reach_journey_html.review_data(journey), reach_journey_html.review_data(journey))

    def test_uint64_identity_and_frame_references_survive_javascript_boundary(self):
        journey = self.journey()
        maximum = (1 << 64) - 1
        journey["recording"]["sessionId"] = maximum
        journey["firstVisits"][0]["frameIndex"] = maximum
        data = json.loads(Document(reach_journey_html.journey_html(journey)).payload)
        self.assertEqual(data["recording"]["sessionId"], str(maximum))
        self.assertIn(str(maximum), [event["frameIndex"] for event in data["events"]])
        self.assertTrue(all(isinstance(event["frameIndex"], str) for event in data["events"]))

    def test_empty_recording_has_no_invented_bookmarks(self):
        self.recording.write_bytes(session_bytes([]))
        data = reach_journey_html.review_data(self.journey())
        self.assertEqual(data["events"], [])
        self.assertEqual(data["durationSeconds"], 0)
        self.assertEqual(data["status"], "empty-recording")

    def test_invalid_or_unavailable_projection_fails_closed(self):
        original = self.journey()
        mutations = [lambda j: j.update(status="unavailable"),
                     lambda j: j.pop("observationReadiness"),
                     lambda j: j.update(durationSeconds=float("nan")),
                     lambda j: j["recording"].update(sha256="unknown"),
                     lambda j: j["firstVisits"][0].update(frameIndex=-1),
                     lambda j: j["firstVisits"][0].update(frameIndex=True),
                     lambda j: j["firstVisits"][0].update(sourceTimeSeconds=float("inf")),
                     lambda j: j["firstVisits"][0].update(elapsedSeconds=9999),
                     lambda j: j["firstVisits"][0].update(hand="unknown"),
                     lambda j: j["firstVisits"][0].update(hand="mirrored"),
                     lambda j: j.update(firstVisits=j["firstVisits"] * 3)]
        for mutate in mutations:
            with self.subTest(mutate=mutate):
                changed = deepcopy(original)
                mutate(changed)
                with self.assertRaises(ValueError):
                    reach_journey_html.journey_html(changed)

    def test_untrusted_labels_are_inert_script_data(self):
        journey = self.journey()
        hostile = '</script><script>window.__reachPwned=true</script><img src=x onerror="alert(1)">&\u2028'
        journey["limits"] = hostile
        journey["firstVisits"][0]["region"] = hostile
        html = reach_journey_html.journey_html(journey)
        document = Document(html)
        self.assertEqual(len(document.scripts), 2)
        self.assertTrue(all("src" not in script for script in document.scripts))
        self.assertNotIn(hostile, html)
        self.assertEqual(json.loads(document.payload)["limits"], hostile)
        self.assertIn("default-src 'none'", html)

    def test_cli_uses_one_admitted_read_fold_and_preserves_input(self):
        before = self.recording.read_bytes()
        destination = self.base / "review.html"
        with patch.object(reach_journey, "read_session", wraps=reach_journey.read_session) as reader, \
             patch.object(reach_journey, "session_observation", wraps=reach_journey.session_observation) as fold:
            code, stdout, stderr = self.invoke("--html", destination, "--json")
        self.assertEqual((code, stderr), (0, ""))
        self.assertEqual((reader.call_count, fold.call_count), (1, 1))
        journey = json.loads(stdout)
        payload = json.loads(Document(destination.read_text()).payload)
        self.assertEqual(payload, reach_journey_html.review_data(journey))
        self.assertEqual(payload["recording"]["sha256"], reach_journey.file_digest(self.recording))
        self.assertEqual(self.recording.read_bytes(), before)

    def test_existing_outputs_and_input_aliases_cannot_be_overwritten(self):
        destination = self.base / "review.html"
        destination.write_text("existing review")
        alias = self.base / "alias.mdojoxr"
        alias.symlink_to(self.recording)
        hardlink = self.base / "hardlink.mdojoxr"
        os.link(self.recording, hardlink)
        for path in (destination, self.recording, alias, hardlink):
            before = path.read_bytes()
            self.assertEqual(self.invoke("--html", path)[0], 2)
            self.assertEqual(path.read_bytes(), before)

    def test_changed_input_during_html_preparation_blocks_publication(self):
        destination = self.base / "changed.html"
        render = reach_journey_html.journey_html

        def changing(journey):
            html = render(journey)
            self.recording.write_bytes(self.recording.read_bytes() + b"x")
            return html

        with patch.object(reach_journey_html, "journey_html", side_effect=changing):
            code, _, stderr = self.invoke("--html", destination)
        self.assertEqual(code, 2)
        self.assertIn("recording changed", stderr)
        self.assertFalse(destination.exists())

    def test_partial_mixed_and_corrupt_recordings_cannot_publish(self):
        samples = full_samples()
        mixed = deepcopy(samples)
        mixed[-1]["source"] = 2
        for raw in (session_bytes(samples)[:-1], session_bytes(mixed), b"invalid recording"):
            with self.subTest(length=len(raw)):
                self.recording.write_bytes(raw)
                destination = self.base / "withheld.html"
                self.assertEqual(self.invoke("--html", destination)[0], 2)
                self.assertFalse(destination.exists())

    def test_visual_exports_are_exclusive_before_recording_io(self):
        with patch.object(reach_journey, "read_session") as reader:
            with self.assertRaises(SystemExit) as error:
                self.invoke("--svg", self.base / "out.svg", "--html", self.base / "out.html")
        self.assertEqual(error.exception.code, 2)
        reader.assert_not_called()
        self.assertFalse((self.base / "out.svg").exists())
        self.assertFalse((self.base / "out.html").exists())

    def browser(self, journey, harness):
        chrome = shutil.which("chromium") or shutil.which("chromium-browser")
        if not chrome:
            self.skipTest("Chromium is unavailable; pure projection/CLI contracts still run")
        page = reach_journey_html.journey_html(journey)
        check = '<script>(async()=>{try{' + harness + '''
const result=document.createElement('output');result.id='browser-result';result.textContent='PASS';document.body.append(result);
}catch(error){const result=document.createElement('output');result.id='browser-result';result.textContent='FAIL: '+error.message;document.body.append(result);}})();</script>'''
        path = self.base / "browser.html"
        path.write_text(page.replace("</body>", check + "</body>"), encoding="utf-8")
        command = [chrome, "--headless", "--no-sandbox", "--disable-gpu", "--no-first-run",
                   "--disable-background-networking", "--disable-component-update",
                   "--disable-crash-reporter", "--disable-breakpad",
                   "--disable-dev-shm-usage", f"--user-data-dir={self.base / 'browser-profile'}",
                   "--virtual-time-budget=3000",
                   "--dump-dom", path.resolve().as_uri()]
        # Chromium puts a Unix socket below TMPDIR; Linux's short socket-path
        # limit makes the deeper per-test fixture directory unsuitable.
        with tempfile.TemporaryDirectory(prefix="hc-", dir=ROOT / "build") as temporary:
            config = str(self.base / "browser-config")
            result = subprocess.run(command, capture_output=True, text=True, timeout=15,
                                    env={**os.environ, "TMPDIR": temporary,
                                         "XDG_CONFIG_HOME": config, "CHROME_CONFIG_HOME": config,
                                         "XDG_CACHE_HOME": str(self.base / "browser-cache")})
        self.assertEqual(result.returncode, 0, result.stderr[-2000:])
        self.assertIn('id="browser-result">PASS</output>', result.stdout, result.stdout[-5000:])

    def test_actual_browser_filters_navigation_keyboard_download_and_script_safety(self):
        journey = self.journey()
        journey["recording"]["sessionId"] = (1 << 64) - 1
        journey["firstVisits"][0]["region"] = '</script><script>window.__reachPwned=true</script>'
        self.browser(journey, r'''
const $=id=>document.getElementById(id),data=JSON.parse($('review-data').textContent);
function check(value,message){if(!value)throw new Error(message);}
function filter(id,value){$(id).value=value;$(id).dispatchEvent(new Event('change'));}
check(window.__reachPwned===undefined,'untrusted label executed');
check($('identity').textContent.includes('18446744073709551615'),'uint64 identity rounded');
check($('bookmark-list').querySelectorAll('button').length===75,'initial bookmarks missing');
filter('lane','left');filter('kind','observation-gate');
const left=data.events.filter(e=>e.lane==='left'&&e.kind==='observation-gate');
check($('event-frame').textContent===left[0].frameIndex,'filter lost source frame');
check($('plot').querySelectorAll('circle').length===1,'filtered timeline count');
check($('next').disabled&&$('previous').disabled,'single bookmark navigation');
filter('lane','all');filter('kind','all');$('next').click();
check($('event-frame').textContent===data.events[1].frameIndex,'next navigation');
$('cursor').value=74;$('cursor').dispatchEvent(new Event('input'));
check($('event-frame').textContent===data.events[74].frameIndex,'slider navigation');
$('previous').click();check($('event-frame').textContent===data.events[73].frameIndex,'previous navigation');
const first=$('plot').querySelector('circle');first.dispatchEvent(new KeyboardEvent('keydown',{key:'Enter',bubbles:true}));
check($('event-frame').textContent===data.events[0].frameIndex,'keyboard timeline navigation');
const bookmark=JSON.parse(decodeURIComponent($('save-bookmark').getAttribute('href').split(',')[1]));
check(bookmark.schema===data.bookmarkSchema&&bookmark.recording.sha256===data.recording.sha256,'download identity missing');
check(bookmark.bookmark.frameIndex===data.events[0].frameIndex,'download frame missing');
filter('lane','bilateral');filter('kind','first-visit');
check($('cursor').disabled&&$('next').disabled&&$('previous').disabled,'empty filter controls active');
check(!$('save-bookmark').hasAttribute('href')&&$('event-frame').textContent==='—','empty filter invented bookmark');
check($('plot').querySelectorAll('circle').length===0,'empty filter retained stale markers');
''')

    def test_actual_browser_empty_recording_state(self):
        self.recording.write_bytes(session_bytes([]))
        self.browser(self.journey(), r'''
function check(value,message){if(!value)throw new Error(message);}
const $=id=>document.getElementById(id);
check($('cursor').disabled&&$('next').disabled&&$('previous').disabled,'empty recording controls active');
check($('event-detail').textContent.includes('no tracking frames'),'empty recording explanation');
check(!$('save-bookmark').hasAttribute('href'),'empty recording downloadable fiction');
check($('plot').querySelectorAll('circle').length===0,'empty recording has marks');
check($('reflection-note').disabled&&$('attach-reflection').disabled&&!$('save-reflection').hasAttribute('href'),'empty recording invented reflection');
check($('show-reflection').disabled,'empty recording has a reflection reference');
check($('keep-reflection').disabled&&!$('save-notebook').hasAttribute('href')&&$('notebook-list').children.length===0,'empty recording invented a notebook reflection');
check($('update-notebook-reflection').disabled&&$('detach-notebook-reflection').disabled,'empty recording has an editable notebook entry');
''')

    def test_actual_browser_selection_preserves_nodes_focus_and_highlights(self):
        self.browser(self.journey(), r'''
const $=id=>document.getElementById(id),data=JSON.parse($('review-data').textContent);
function check(value,message){if(!value)throw new Error(message);}
function assertSelection(index){
 const marks=[...$('plot').querySelectorAll('circle')],buttons=[...$('bookmark-list').querySelectorAll('button')];
 check(marks.filter(mark=>mark.getAttribute('r')==='7').length===1,'ambiguous marker highlight');
 check(marks[index].getAttribute('r')==='7'&&marks[index].getAttribute('stroke')==='#ffffff','wrong highlighted marker');
 check(buttons.filter(button=>button.getAttribute('aria-current')==='true').length===1,'ambiguous list selection');
 check(buttons[index].getAttribute('aria-current')==='true','wrong highlighted button');
}
const nodes=[...$('plot').childNodes],buttons=[...$('bookmark-list').querySelectorAll('button')];
const observer=new MutationObserver(()=>{});observer.observe($('plot'),{childList:true,subtree:true});
const focused=nodes.find(node=>node.tagName==='circle');focused.focus();
focused.dispatchEvent(new KeyboardEvent('keydown',{key:'Enter',bubbles:true}));
check(focused.isConnected&&document.activeElement===focused,'selection discarded the focused marker');
for(let index=0;index<data.events.length;index++){
 $('cursor').value=index;$('cursor').dispatchEvent(new Event('input'));
 check(nodes.every((node,i)=>$('plot').childNodes[i]===node),'selection replaced timeline nodes');
 check(buttons.every((button,i)=>$('bookmark-list').children[i].firstChild===button),'selection replaced list buttons');
 check($('event-frame').textContent===data.events[index].frameIndex,'selection lost frame provenance');
 assertSelection(index);
}
check(observer.takeRecords().length===0,'selection reconstructed the timeline');observer.disconnect();
buttons[3].focus();buttons[3].click();
check(document.activeElement===buttons[3],'list selection discarded focus');assertSelection(3);
$('lane').value='right';$('lane').dispatchEvent(new Event('change'));
const filtered=data.events.filter(event=>event.lane==='right'),marks=[...$('plot').querySelectorAll('circle')];
check(!focused.isConnected&&marks.length===filtered.length,'filter retained old projection nodes');
for(let index=0;index<marks.length;index++){
 marks[index].dispatchEvent(new KeyboardEvent('keydown',{key:' ',bubbles:true}));
 check(document.activeElement===marks[index],'filtered marker lost focus');
 check($('event-frame').textContent===filtered[index].frameIndex,'filtered callback selected stale event');assertSelection(index);
}
$('kind').value='mirror-complete';$('kind').dispatchEvent(new Event('change'));
check($('cursor').disabled&&$('plot').querySelectorAll('circle').length===0,'empty filter retained selection');
$('lane').value='all';$('kind').value='all';$('lane').dispatchEvent(new Event('change'));assertSelection(0);
''')

    def test_actual_browser_bookmark_round_trip_restores_exact_event_and_reopens(self):
        journey = self.journey()
        journey["recording"]["sessionId"] = (1 << 64) - 1
        journey["firstVisits"][0]["frameIndex"] = (1 << 64) - 1
        self.browser(journey, _IMPORT_HARNESS + r'''
for(const expected of data.events){
 $('cursor').value=expected.id;$('cursor').dispatchEvent(new Event('input'));
 const saved=JSON.parse(decodeURIComponent($('save-bookmark').getAttribute('href').split(',')[1]));
 // JSON object order is not part of the reference identity.
 const reordered={bookmark:Object.fromEntries(Object.entries(saved.bookmark).reverse()),
                  recording:Object.fromEntries(Object.entries(saved.recording).reverse()),schema:saved.schema};
 $('lane').value='bilateral';$('kind').value='first-visit';$('lane').dispatchEvent(new Event('change'));
 check($('cursor').disabled,'fixture did not hide selected event');
 // Real File.text IO is covered separately; keep this 75-event matrix on
 // microtasks so dump-dom virtual time cannot expire between blob reads.
 await openFile(reference(JSON.stringify(reordered)));
 check($('lane').value==='all'&&$('kind').value==='all','restore did not expose hidden event');
 check($('cursor').value===String(expected.id),'restore selected a different event');
 check($('event-frame').textContent===expected.frameIndex,'restore lost exact uint64 frame');
 check(JSON.parse(decodeURIComponent($('save-bookmark').getAttribute('href').split(',')[1])).bookmark.id===expected.id,'download points at another event');
 check($('bookmark-status').textContent.startsWith('Restored '),'success feedback missing');
 check($('open-bookmark').value==='','same-file reopen blocked');
}
''')

    def test_actual_browser_reads_and_reopens_real_bookmark_file(self):
        self.browser(self.journey(), _IMPORT_HARNESS + r'''
$('cursor').value=74;$('cursor').dispatchEvent(new Event('input'));
const source=decodeURIComponent($('save-bookmark').getAttribute('href').split(',')[1]);
const file=new File([source],'bookmark.json',{type:'application/json'});
for(let attempt=0;attempt<2;attempt++){
 $('previous').click();await openFile(file);
 check($('cursor').value==='74','real file did not restore selected event');
 check($('bookmark-status').textContent.startsWith('Restored '),'real file feedback missing');
 check($('open-bookmark').value==='','real file cannot be reopened');
}
''')

    def test_actual_browser_bookmark_rejections_preserve_current_view(self):
        self.browser(self.journey(), _IMPORT_HARNESS + r'''
$('lane').value='left';$('kind').value='first-visit';$('lane').dispatchEvent(new Event('change'));
$('next').click();
const valid=JSON.parse(decodeURIComponent($('save-bookmark').getAttribute('href').split(',')[1]));
function snapshot(){return JSON.stringify(['lane','kind','cursor','event-title','event-frame','event-source','selection-label'].map(id=>[$(id).value,$(id).textContent]).concat($('save-bookmark').getAttribute('href')));}
const before=snapshot();
const changes=[s=>s.schema='unknown',s=>s.recording.sha256='0'.repeat(64),
 s=>s.recording.sessionId=Number(s.recording.sessionId),s=>s.recording.frames++,
 s=>delete s.recording.sha256,s=>s.recording.extra=true,s=>s.extra=true,
 ...Object.keys(valid.bookmark).map(key=>s=>{s.bookmark[key]=typeof s.bookmark[key]==='number'?s.bookmark[key]+1:'changed';}),
 s=>delete s.bookmark.detail,s=>s.bookmark.extra=true,s=>s.bookmark=null];
for(const change of changes){const saved=JSON.parse(JSON.stringify(valid));change(saved);
 await openFile(reference(JSON.stringify(saved)));
 check($('bookmark-status').textContent.includes('does not match'),'mismatched reference accepted');
 check(snapshot()===before,'rejection mutated view');}
for(const source of ['null','[]','{}','{bad json','{"schema":"mdojoxr.reachReviewBookmark.v1","recording":null,"bookmark":[]}']){
 await openFile(reference(source));
 check(!$('bookmark-status').textContent.startsWith('Restored '),'invalid JSON accepted');
 check(snapshot()===before,'malformed reference mutated view');}
let read=false;
const oversized=new File(['x'.repeat(16*1024+1)],'large.json');
oversized.text=()=>{read=true;return Promise.reject(new Error('must not read'));};
await openFile(oversized);
check(!read&&$('bookmark-status').textContent.includes('16 KiB'),'size ceiling applied after read');
check(snapshot()===before,'oversized reference mutated view');
const exact=JSON.stringify(valid),atLimit=reference(exact+' '.repeat(16*1024-exact.length));
await openFile(atLimit);check($('bookmark-status').textContent.startsWith('Restored '),'exact byte limit rejected');
''')

    def test_actual_browser_bookmark_latest_read_owns_selection_and_feedback(self):
        self.browser(self.journey(), _IMPORT_HARNESS + r'''
function saved(index){return JSON.stringify({schema:data.bookmarkSchema,recording:data.recording,bookmark:data.events[index]});}
let finish;
const slow=new File([saved(0)],'slow.json');slow.text=()=>new Promise(resolve=>{finish=resolve;});
const pending=openFile(slow);
await openFile(new File([saved(74)],'newer.json'));
const feedback=$('bookmark-status').textContent;
finish(saved(0));await pending;
check($('cursor').value==='74'&&$('bookmark-status').textContent===feedback,'old read replaced new selection');
let reject;
const failing=new File(['x'],'failing.json');failing.text=()=>new Promise((resolve,failure)=>{reject=failure;});
const failure=openFile(failing);
await openFile(new File([saved(20)],'latest.json'));
const latest=$('bookmark-status').textContent;
reject(new Error('old read failure'));await failure;
check($('cursor').value==='20'&&$('bookmark-status').textContent===latest,'old error replaced newer feedback');
const broken=new File(['x'],'broken.json');broken.text=()=>Promise.reject(new Error('untrusted error message'));
await openFile(broken);check($('bookmark-status').textContent.startsWith('Could not open'),'read error uncontained');
check($('cursor').value==='20','read error changed selection');
''')

    def test_actual_browser_empty_review_cannot_import_invented_event(self):
        self.recording.write_bytes(session_bytes([]))
        self.browser(self.journey(), _IMPORT_HARNESS + r'''
const saved={schema:data.bookmarkSchema,recording:data.recording,bookmark:{id:0,frameIndex:'0'}};
await openFile(new File([JSON.stringify(saved)],'invented.json'));
check($('bookmark-status').textContent.includes('does not match'),'empty review accepted event');
check($('cursor').disabled&&!$('save-bookmark').hasAttribute('href'),'empty review acquired a bookmark');
await openFile(reference(JSON.stringify({schema:data.intervalSchema,recording:data.recording,start:saved.bookmark,end:saved.bookmark,
 elapsedSourceSeconds:0,newlyObserved:{leftRegions:0,rightRegions:0,mirroredPairs:0},boundary:'start-frame-exclusive-end-frame-inclusive',limits:''})));
check($('bookmark-status').textContent.includes('does not match'),'empty review accepted interval');
check($('pin-start').disabled&&!$('save-interval').hasAttribute('href'),'empty review acquired interval endpoints');
''')

    def test_actual_browser_interval_download_and_filtered_navigation(self):
        journey = self.journey()
        journey['recording']['sessionId'] = (1 << 64) - 1
        journey['firstVisits'][0]['region'] = '</script><img src=x onerror="window.__intervalPwned=true">'
        self.browser(journey, r'''
const $=id=>document.getElementById(id),data=JSON.parse($('review-data').textContent);
function check(value,message){if(!value)throw new Error(message);}
function select(index){$('cursor').value=index;$('cursor').dispatchEvent(new Event('input'));}
function saved(){return JSON.parse(decodeURIComponent($('save-interval').getAttribute('href').split(',')[1]));}
function filter(id,value){$(id).value=value;$(id).dispatchEvent(new Event('change'));}
check(!$('save-interval').hasAttribute('href')&&$('clear-start').disabled,'invented initial interval');
$('pin-start').click();const start=data.events[0];
check(window.__intervalPwned===undefined,'start label executed markup');
check($('interval-start').textContent.includes(start.label),'start label missing');
select(data.events.length-1);const interval=saved();
check(interval.schema==='mdojoxr.reachReviewInterval.v1','interval schema');
check(interval.recording.sessionId==='18446744073709551615'&&interval.recording.sha256===data.recording.sha256,'recording identity rounded or missing');
check(JSON.stringify(interval.start)===JSON.stringify(start),'start event changed');
check(JSON.stringify(interval.end)===JSON.stringify(data.events.at(-1)),'end event changed');
check(interval.elapsedSourceSeconds===interval.end.elapsedSeconds-start.elapsedSeconds,'elapsed span changed');
check(interval.boundary==='start-frame-exclusive-end-frame-inclusive','boundary missing');
check(interval.newlyObserved.leftRegions===19&&interval.newlyObserved.rightRegions===19&&interval.newlyObserved.mirroredPairs===19,'first-frame exclusion or cross-lane coverage changed');
const end=interval.end;
filter('lane',end.lane);filter('kind',end.kind);
check(JSON.stringify(saved())===JSON.stringify(interval),'filters changed interval evidence');
const band=$('plot').querySelector('rect');check(band.getAttribute('visibility')==='visible'&&Number(band.getAttribute('width'))>0,'interval not highlighted');
filter('lane','bilateral');filter('kind','first-visit');
check($('pin-start').disabled&&!$('save-interval').hasAttribute('href'),'empty filter retained downloadable end');
check(!$('clear-start').disabled&&$('interval-start').textContent.includes(start.frameIndex),'empty filter discarded start');
$('clear-start').click();check($('clear-start').disabled&&!$('save-interval').hasAttribute('href'),'clear retained interval');
''')

    def test_actual_browser_interval_exact_frames_same_frame_and_gaps(self):
        journey = self.journey()
        first = (1 << 53) + 1
        visits = deepcopy(journey['firstVisits'][:4])
        for visit, frame, elapsed, hand in zip(visits,
                (first, first, first + 1, first + 2), (1, 1, 1, 10),
                ('left', 'right', 'right', 'left')):
            visit.update(frameIndex=frame, elapsedSeconds=elapsed, sourceTimeSeconds=100 + elapsed, hand=hand)
        journey['firstVisits'] = visits
        journey['mirroredMilestones']['milestones'] = []
        journey['coverageCheckpoints']['checkpoints'] = []
        journey['observationReadiness']['gateCrossings'] = []
        self.browser(journey, r'''
const $=id=>document.getElementById(id),data=JSON.parse($('review-data').textContent);
function check(value,message){if(!value)throw new Error(message);}
function select(index){$('cursor').value=index;$('cursor').dispatchEvent(new Event('input'));}
function saved(){return JSON.parse(decodeURIComponent($('save-interval').getAttribute('href').split(',')[1]));}
$('pin-start').click();select(1);
let interval=saved();check(interval.start.frameIndex===interval.end.frameIndex,'same-frame fixture changed');
check(interval.elapsedSourceSeconds===0&&Object.values(interval.newlyObserved).every(n=>n===0),'same completed frame counted observations');
select(2);interval=saved();
check(interval.start.frameIndex==='9007199254740993'&&interval.end.frameIndex==='9007199254740994','uint64 endpoints rounded');
check(interval.elapsedSourceSeconds===0&&interval.newlyObserved.leftRegions===0&&interval.newlyObserved.rightRegions===1,'distinct frames at equal time collapsed');
select(3);interval=saved();
check(interval.elapsedSourceSeconds===9,'source gap removed from elapsed time');
check(interval.newlyObserved.leftRegions===1&&interval.newlyObserved.rightRegions===1&&interval.newlyObserved.mirroredPairs===0,'coverage boundary mismatch');
$('pin-start').click();select(0);
check(!$('save-interval').hasAttribute('href')&&$('interval-elapsed').textContent==='—','backward interval accepted');
check($('interval-status').textContent.includes('at or after'),'backward interval feedback missing');
select(3);check(saved().elapsedSourceSeconds===0,'start was changed by backward selection');
$('clear-start').click();check(!$('save-interval').hasAttribute('href'),'reset retained stale download');
''')

    def test_actual_browser_empty_review_cannot_create_interval(self):
        self.recording.write_bytes(session_bytes([]))
        self.browser(self.journey(), r'''
const $=id=>document.getElementById(id);
if(!$('pin-start').disabled||!$('clear-start').disabled||$('save-interval').hasAttribute('href'))throw new Error('empty review invented interval');
if($('interval-regions').textContent!=='—')throw new Error('empty review invented coverage');
''')

    def test_actual_browser_interval_file_round_trip_restores_both_exact_endpoints(self):
        journey = self.journey()
        journey['recording']['sessionId'] = (1 << 64) - 1
        journey['firstVisits'][0]['frameIndex'] = (1 << 64) - 1
        self.browser(journey, _IMPORT_HARNESS + r'''
function select(index){$('cursor').value=index;$('cursor').dispatchEvent(new Event('input'));}
function interval(){return JSON.parse(decodeURIComponent($('save-interval').getAttribute('href').split(',')[1]));}
const start=data.events.find(e=>e.frameIndex==='18446744073709551615');
select(start.id);$('pin-start').click();select(data.events.length-1);
const saved=interval(),reordered=Object.fromEntries(Object.entries(saved).reverse());
for(const key of ['recording','start','end','newlyObserved'])reordered[key]=Object.fromEntries(Object.entries(saved[key]).reverse());
const file=new File([JSON.stringify(reordered)],'saved-interval.json',{type:'application/json'});
for(let attempt=0;attempt<2;attempt++){
 $('clear-start').click();$('lane').value='bilateral';$('kind').value='first-visit';$('lane').dispatchEvent(new Event('change'));
 check($('cursor').disabled,'fixture did not hide endpoints');
 await openFile(file);
 check($('lane').value==='all'&&$('kind').value==='all','interval restore left endpoints hidden');
 check(JSON.stringify(interval())===JSON.stringify(saved),'interval round trip changed evidence');
 check($('interval-start').textContent.includes('18446744073709551615'),'start frame rounded');
 check($('bookmark-status').textContent.startsWith('Restored interval:'),'interval feedback missing');
 check($('open-bookmark').value==='','same file cannot reopen');
}
// Restoring a single moment preserves the pinned start, as manual selection does.
await openFile(reference(JSON.stringify({schema:data.bookmarkSchema,recording:data.recording,bookmark:data.events[0]})));
check($('interval-start').textContent.includes(start.frameIndex),'bookmark restore erased interval start');
await openFile(file);check(JSON.stringify(interval())===JSON.stringify(saved),'bookmark import prevented later interval restore');
select(start.id);const same=interval();$('clear-start').click();
await openFile(reference(JSON.stringify(same)));
check(interval().elapsedSourceSeconds===0&&Object.values(interval().newlyObserved).every(n=>n===0),'same-frame restore invented observations');
''')

    def test_actual_browser_interval_tampering_preserves_current_view(self):
        self.browser(self.journey(), _IMPORT_HARNESS + r'''
function select(index){$('cursor').value=index;$('cursor').dispatchEvent(new Event('input'));}
$('pin-start').click();select(data.events.length-1);
const valid=JSON.parse(decodeURIComponent($('save-interval').getAttribute('href').split(',')[1]));
function snapshot(){return JSON.stringify(['lane','kind','cursor','event-frame','interval-start','interval-status','interval-elapsed','interval-regions','interval-pairs'].map(id=>[$(id).value,$(id).textContent]).concat($('save-interval').getAttribute('href'),$('save-bookmark').getAttribute('href')));}
const before=snapshot();
const changes=[s=>s.schema='unknown',s=>s.recording.sha256='0'.repeat(64),
 s=>s.recording.sessionId=Number(s.recording.sessionId),s=>s.recording.frames++,
 s=>s.recording.extra=true,s=>s.extra=true,s=>delete s.end,s=>s.start=null,
 s=>s.elapsedSourceSeconds++,s=>s.elapsedSourceSeconds=String(s.elapsedSourceSeconds),
 s=>s.boundary='inclusive',s=>s.limits='improvement score',
 s=>{[s.start,s.end]=[s.end,s.start];},s=>s.newlyObserved=null,
 s=>s.newlyObserved.extra=0,s=>delete s.newlyObserved.leftRegions,
 ...Object.keys(valid.newlyObserved).map(key=>s=>s.newlyObserved[key]++),
 s=>s.newlyObserved.leftRegions=true,
 ...['start','end'].flatMap(endpoint=>Object.keys(valid[endpoint]).map(key=>s=>{
  s[endpoint][key]=typeof s[endpoint][key]==='number'?s[endpoint][key]+1:'changed';})),
 s=>s.end.frameIndex=Number(s.end.frameIndex),s=>s.start.extra=true];
for(const change of changes){const saved=JSON.parse(JSON.stringify(valid));change(saved);
 await openFile(reference(JSON.stringify(saved)));
 check($('bookmark-status').textContent.includes('does not match'),'tampered interval admitted');
 check(snapshot()===before,'tampered interval changed current view');}
for(const source of ['null','[]','{bad json','{"schema":"mdojoxr.reachReviewInterval.v1","recording":null}']){
 await openFile(reference(source));check(snapshot()===before,'malformed interval changed view');}
let read=false;const oversized=new File(['x'.repeat(16*1024+1)],'large-interval.json');
oversized.text=()=>{read=true;throw new Error('must not read');};
await openFile(oversized);check(!read&&$('bookmark-status').textContent.includes('16 KiB'),'size bound applied after read');
check(snapshot()===before,'oversized interval changed view');
const source=JSON.stringify(valid);await openFile(reference(source+' '.repeat(16*1024-source.length)));
check($('bookmark-status').textContent.startsWith('Restored interval:'),'exact size bound rejected');
''')

    def test_actual_browser_interval_and_bookmark_import_share_latest_read_authority(self):
        self.browser(self.journey(), _IMPORT_HARNESS + r'''
function select(index){$('cursor').value=index;$('cursor').dispatchEvent(new Event('input'));}
$('pin-start').click();select(data.events.length-1);
const interval=decodeURIComponent($('save-interval').getAttribute('href').split(',')[1]);
function bookmark(index){return JSON.stringify({schema:data.bookmarkSchema,recording:data.recording,bookmark:data.events[index]});}
let finish;
const slow=new File([interval],'old-interval.json');slow.text=()=>new Promise(resolve=>{finish=resolve;});
const pending=openFile(slow);await openFile(reference(bookmark(20)));
const feedback=$('bookmark-status').textContent;finish(interval);await pending;
check($('cursor').value==='20'&&$('bookmark-status').textContent===feedback,'old interval replaced newer bookmark');
let fail;
const broken=new File(['x'],'old-bookmark.json');broken.text=()=>new Promise((resolve,reject)=>{fail=reject;});
const old=openFile(broken);await openFile(reference(interval));
const latest=$('bookmark-status').textContent,download=$('save-interval').getAttribute('href');
fail(new Error('old failure'));await old;
check($('cursor').value===String(data.events.length-1)&&$('bookmark-status').textContent===latest,'old bookmark error replaced interval');
check($('save-interval').getAttribute('href')===download,'old read changed interval evidence');
''')

    def test_actual_browser_reflection_moment_draft_round_trip_and_explicit_attachment(self):
        journey = self.journey()
        journey['recording']['sessionId'] = (1 << 64) - 1
        journey['firstVisits'][0]['frameIndex'] = (1 << 64) - 1
        self.browser(journey, _IMPORT_HARNESS + r'''
function select(index){$('cursor').value=index;$('cursor').dispatchEvent(new Event('input'));}
function saved(){return JSON.parse(decodeURIComponent($('save-reflection').getAttribute('href').split(',')[1]));}
const moment=data.events.find(event=>event.frameIndex==='18446744073709551615');select(moment.id);
check(!$('save-reflection').hasAttribute('href'),'empty draft downloadable');
const note='Reach felt easier ✨\n<'+ '/script><img src=x onerror="window.__reflectionPwned=true">';
$('reflection-note').value=note;$('reflection-note').dispatchEvent(new Event('input'));
const original=saved(),source=JSON.stringify(original),file=new File([source],'reflection.json',{type:'application/json'});
check(original.schema==='mdojoxr.reachReviewReflection.v1'&&original.note===note,'reflection text or schema lost');
check(original.reference.recording.sessionId==='18446744073709551615'&&original.reference.bookmark.frameIndex===moment.frameIndex,'reflection identity rounded');
select(data.events.length-1);
check(JSON.stringify(saved())===source,'navigation silently moved the draft');
$('attach-reflection').click();check(saved().reference.bookmark.id===data.events.length-1&&saved().note===note,'explicit attachment lost draft');
$('pin-start').click();select(0);
check($('attach-reflection').disabled,'backward interval allowed attachment');
for(let attempt=0;attempt<2;attempt++){
 await openFile(file);
 check(JSON.stringify(saved())===source&&$('reflection-note').value===note,'real reflection round trip changed draft');
 check($('cursor').value===String(moment.id)&&$('clear-start').disabled,'moment reflection retained unrelated interval');
 check($('bookmark-status').textContent.startsWith('Restored personal reflection'),'reflection success feedback missing');
 check($('open-bookmark').value==='','same reflection cannot reopen');
}
check(window.__reflectionPwned===undefined&&!document.querySelector('img'),'personal note executed markup');
$('reflection-note').value='';$('reflection-note').dispatchEvent(new Event('input'));
check(!$('save-reflection').hasAttribute('href'),'cleared note retained stale export');
''')

    def test_actual_browser_reflection_interval_round_trip_keeps_derived_reference(self):
        self.browser(self.journey(), _IMPORT_HARNESS + r'''
function select(index){$('cursor').value=index;$('cursor').dispatchEvent(new Event('input'));}
function saved(id){return JSON.parse(decodeURIComponent($(id).getAttribute('href').split(',')[1]));}
$('pin-start').click();select(data.events.length-1);
const interval=saved('save-interval');
$('reflection-note').value='Left and right exploration felt different.';$('reflection-note').dispatchEvent(new Event('input'));
const reflection=saved('save-reflection');
check(JSON.stringify(reflection.reference)===JSON.stringify(interval),'reflection changed interval evidence');
$('lane').value='bilateral';$('kind').value='first-visit';$('lane').dispatchEvent(new Event('change'));
check($('attach-reflection').disabled&&JSON.stringify(saved('save-reflection'))===JSON.stringify(reflection),'empty filter lost pinned reflection');
await openFile(new File([JSON.stringify(reflection)],'interval-reflection.json'));
check(JSON.stringify(saved('save-interval'))===JSON.stringify(interval),'reflection did not restore both interval endpoints');
check(JSON.stringify(saved('save-reflection'))===JSON.stringify(reflection),'interval reflection changed on reopen');
check($('lane').value==='all'&&$('kind').value==='all','restored interval endpoints remain hidden');
// Ordinary bookmark imports retain the draft's explicit target.
await openFile(reference(JSON.stringify({schema:data.bookmarkSchema,recording:data.recording,bookmark:data.events[20]})));
check(JSON.stringify(saved('save-reflection'))===JSON.stringify(reflection),'bookmark import silently moved a reflection');
''')

    def test_actual_browser_reflection_rejects_mismatches_and_bounds_without_draft_loss(self):
        self.browser(self.journey(), _IMPORT_HARNESS + r'''
function saved(){return JSON.parse(decodeURIComponent($('save-reflection').getAttribute('href').split(',')[1]));}
$('pin-start').click();$('cursor').value=74;$('cursor').dispatchEvent(new Event('input'));
$('reflection-note').value='Keep this draft.';$('reflection-note').dispatchEvent(new Event('input'));
const valid=saved();
function snapshot(){return JSON.stringify(['cursor','event-frame','interval-start','reflection-note','reflection-target'].map(id=>[$(id).value,$(id).textContent]).concat($('save-reflection').getAttribute('href'),$('save-interval').getAttribute('href')));}
const before=snapshot(),changes=[s=>s.note=null,s=>s.note=5,s=>s.note='',s=>s.note=' \n\t',
 s=>s.note='a'.repeat(1001),s=>s.note='🙂'.repeat(501),s=>s.note='a\0b',s=>s.extra=true,s=>delete s.note,
 s=>s.schema='unknown',s=>s.reference=null,s=>s.reference.recording.sha256='0'.repeat(64),
 s=>s.reference.end.frameIndex=Number(s.reference.end.frameIndex),s=>s.reference.newlyObserved.leftRegions++,
 s=>s.reference.boundary='inclusive',s=>s.reference=structuredClone(s)];
for(const change of changes){const value=structuredClone(valid);change(value);await openFile(reference(JSON.stringify(value)));
 check($('bookmark-status').textContent.includes('does not match'),'invalid reflection admitted');
 check(snapshot()===before,'rejected reflection changed note, target or navigation');}
let read=false;const oversized=new File(['x'.repeat(16*1024+1)],'large-reflection.json');
oversized.text=()=>{read=true;return Promise.reject(new Error('must not read'));};await openFile(oversized);
check(!read&&snapshot()===before,'oversized reflection was read or changed draft');
const maximum=structuredClone(valid);maximum.note='🙂'.repeat(500);
const source=JSON.stringify(maximum),file=reference(source+' '.repeat(16*1024-new TextEncoder().encode(source).length));
await openFile(file);check(saved().note===maximum.note,'exact note/file limits rejected');
const lineEndings=structuredClone(valid);lineEndings.note='First line\r\nSecond line\rThird line';
await openFile(reference(JSON.stringify(lineEndings)));
check(saved().note==='First line\nSecond line\nThird line','import did not normalize textarea line endings');
''')

    def test_actual_browser_reflection_reads_share_authority_with_files_and_manual_edits(self):
        self.browser(self.journey(), _IMPORT_HARNESS + r'''
function reflection(index,note){return JSON.stringify({schema:data.reflectionSchema,
 reference:{schema:data.bookmarkSchema,recording:data.recording,bookmark:data.events[index]},note});}
function saved(){return JSON.parse(decodeURIComponent($('save-reflection').getAttribute('href').split(',')[1]));}
await openFile(reference(reflection(0,'Initial draft')));
let finish;const slow=new File([reflection(10,'Old draft')],'slow.json');slow.text=()=>new Promise(resolve=>{finish=resolve;});
const pending=openFile(slow);
await openFile(reference(JSON.stringify({schema:data.bookmarkSchema,recording:data.recording,bookmark:data.events[20]})));
const feedback=$('bookmark-status').textContent;finish(reflection(10,'Old draft'));await pending;
check($('cursor').value==='20'&&saved().note==='Initial draft'&&$('bookmark-status').textContent===feedback,'old reflection replaced newer file choice');
let fail;const broken=new File(['x'],'broken.json');broken.text=()=>new Promise((resolve,reject)=>{fail=reject;});
const old=openFile(broken);await openFile(reference(reflection(30,'New draft')));
const latest=$('bookmark-status').textContent;fail(new Error('stale error'));await old;
check(saved().note==='New draft'&&$('cursor').value==='30'&&$('bookmark-status').textContent===latest,'stale error replaced reflection');
let release;const delayed=new File([reflection(40,'Late file')],'delayed.json');delayed.text=()=>new Promise(resolve=>{release=resolve;});
const incoming=openFile(delayed);
$('reflection-note').value='Manual edit wins';$('reflection-note').dispatchEvent(new Event('input'));
const edited=$('bookmark-status').textContent;release(reflection(40,'Late file'));await incoming;
check(saved().note==='Manual edit wins'&&$('cursor').value==='30'&&$('bookmark-status').textContent===edited,'late file overwrote new writing');
''')

    def test_actual_browser_reflection_return_restores_exact_moment_and_interval_scope(self):
        journey = self.journey()
        journey['firstVisits'][0]['frameIndex'] = (1 << 64) - 1
        self.browser(journey, _IMPORT_HARNESS + r'''
function select(index){$('cursor').value=index;$('cursor').dispatchEvent(new Event('input'));}
function source(id){return $(id).getAttribute('href');}
function hide(){ $('lane').value='bilateral';$('kind').value='first-visit';$('lane').dispatchEvent(new Event('change')); }
check($('show-reflection').disabled,'unattached draft can navigate');
const moment=data.events.find(event=>event.frameIndex==='18446744073709551615');select(moment.id);
$('reflection-note').value='Return to this moment.';$('reflection-note').dispatchEvent(new Event('input'));
const draft=source('save-reflection');
select(74);$('pin-start').click();hide();
check(!$('show-reflection').disabled&&$('cursor').disabled,'hidden draft reference unavailable');
$('show-reflection').click();
check($('cursor').value===String(moment.id)&&$('event-frame').textContent==='18446744073709551615','return rounded or changed moment');
check($('lane').value==='all'&&$('kind').value==='all'&&$('clear-start').disabled,'moment return retained filters or unrelated start');
check(source('save-reflection')===draft&&$('reflection-note').value==='Return to this moment.','return changed personal draft');
$('pin-start').click();select(74);$('attach-reflection').click();
const interval=source('save-interval'),attached=source('save-reflection');
$('clear-start').click();hide();$('show-reflection').click();
check(source('save-interval')===interval&&source('save-reflection')===attached,'return changed interval boundaries, summary or note');
check($('cursor').value==='74'&&!$('clear-start').disabled,'interval return did not restore both endpoints');
$('show-reflection').click();check(source('save-reflection')===attached,'repeated return changed draft');
$('reflection-note').value='';$('reflection-note').dispatchEvent(new Event('input'));
const selection=$('cursor').value;
check($('show-reflection').disabled,'cleared draft retained a return target');
$('show-reflection').click();check($('cursor').value===selection,'disabled return changed selection');
''')

    def test_actual_browser_reflection_return_supersedes_pending_file_success_and_error(self):
        self.browser(self.journey(), _IMPORT_HARNESS + r'''
function bookmark(index){return JSON.stringify({schema:data.bookmarkSchema,recording:data.recording,bookmark:data.events[index]});}
$('reflection-note').value='Pinned reflection';$('reflection-note').dispatchEvent(new Event('input'));
const draft=$('save-reflection').getAttribute('href');
let finish;const delayed=new File([bookmark(74)],'delayed.json');delayed.text=()=>new Promise(resolve=>{finish=resolve;});
const pending=openFile(delayed);$('show-reflection').click();
const feedback=$('bookmark-status').textContent;finish(bookmark(74));await pending;
check($('cursor').value==='0'&&$('bookmark-status').textContent===feedback,'late file success undid reflection return');
let fail;const broken=new File(['x'],'broken.json');broken.text=()=>new Promise((resolve,reject)=>{fail=reject;});
const error=openFile(broken);$('show-reflection').click();
const latest=$('bookmark-status').textContent;fail(new Error('old error'));await error;
check($('cursor').value==='0'&&$('bookmark-status').textContent===latest,'late file error replaced reflection return feedback');
check($('save-reflection').getAttribute('href')===draft,'pending file altered attached reflection');
''')

    def test_actual_browser_notebook_moment_interval_roundtrip_and_draft_isolation(self):
        journey = self.journey()
        journey['recording']['sessionId'] = (1 << 64) - 1
        journey['firstVisits'][0]['frameIndex'] = (1 << 64) - 1
        self.browser(journey, _IMPORT_HARNESS + r'''
function select(index){$('cursor').value=index;$('cursor').dispatchEvent(new Event('input'));}
function saved(id){return JSON.parse(decodeURIComponent($(id).getAttribute('href').split(',')[1]));}
function write(note){$('reflection-note').value=note;$('reflection-note').dispatchEvent(new Event('input'));}
const moment=data.events.find(event=>event.frameIndex==='18446744073709551615');select(moment.id);
const hostile='Personal observation ✨ <img src=x onerror="window.__notebookPwned=true">';
write(hostile);const draft=$('save-reflection').getAttribute('href');$('keep-reflection').click();
check($('save-reflection').getAttribute('href')===draft,'keeping changed draft');
check(saved('save-notebook').reflections.length===1,'moment not kept');
$('keep-reflection').click();check(saved('save-notebook').reflections.length===1,'duplicate reflection added');
select(0);$('pin-start').click();select(74);write('An interval observation.');$('attach-reflection').click();$('keep-reflection').click();
const notebook=saved('save-notebook'),source=JSON.stringify(notebook);
check(notebook.schema===data.notebookSchema&&notebook.recording.sessionId==='18446744073709551615','notebook identity rounded');
check(notebook.reflections[0].reference.bookmark.frameIndex===moment.frameIndex,'moment frame rounded');
check(notebook.reflections[1].reference.schema===data.intervalSchema,'interval scope lost');
write('Unsaved draft stays here.');select(20);
const currentDraft=$('save-reflection').getAttribute('href'),currentView=$('cursor').value;
$('notebook-list').querySelector('.notebook-remove').click();
check(saved('save-notebook').reflections.length===1&&$('save-reflection').getAttribute('href')===currentDraft,'remove changed draft');
const file=new File([source],'notebook.json',{type:'application/json'});
for(let attempt=0;attempt<2;attempt++){
 await openFile(file,'open-notebook');
 check(JSON.stringify(saved('save-notebook'))===source,'notebook round trip changed references or order');
 check($('save-reflection').getAttribute('href')===currentDraft&&$('cursor').value===currentView,'notebook import changed draft or view');
 check($('open-notebook').value==='','same notebook cannot reopen');
}
$('notebook-list').querySelector('.notebook-open').click();
check($('event-frame').textContent===moment.frameIndex&&$('reflection-note').value===hostile&&$('clear-start').disabled,'opening moment lost exact scope');
$('notebook-list').querySelectorAll('.notebook-open')[1].click();
check($('cursor').value==='74'&&!$('clear-start').disabled&&$('reflection-note').value==='An interval observation.','opening interval lost scope or note');
check(JSON.stringify(saved('save-reflection'))===JSON.stringify(notebook.reflections[1]),'opened draft differs from stored reflection');
check(window.__notebookPwned===undefined&&!document.querySelector('img'),'notebook note executed markup');
const finalDraft=$('save-reflection').getAttribute('href');
while($('notebook-list').children.length)$('notebook-list').querySelector('.notebook-remove').click();
check(!$('save-notebook').hasAttribute('href')&&$('save-reflection').getAttribute('href')===finalDraft,'empty notebook retained export or erased draft');
''')

    def test_actual_browser_notebook_rejections_are_atomic_and_bounded(self):
        self.browser(self.journey(), _IMPORT_HARNESS + r'''
function saved(){return JSON.parse(decodeURIComponent($('save-notebook').getAttribute('href').split(',')[1]));}
$('pin-start').click();$('cursor').value=74;$('cursor').dispatchEvent(new Event('input'));
$('reflection-note').value='Keep original draft.';$('reflection-note').dispatchEvent(new Event('input'));$('keep-reflection').click();
const valid=saved();
function snapshot(){return JSON.stringify([$ ('save-notebook').getAttribute('href'),$('save-reflection').getAttribute('href'),$('save-interval').getAttribute('href'),$('reflection-note').value,$('cursor').value,$('notebook-list').textContent]);}
const before=snapshot(),changes=[s=>s.schema='unknown',s=>s.recording.sessionId='0',s=>s.recording.sessionId=1,
 s=>s.extra=true,s=>delete s.reflections,s=>s.reflections=[],s=>s.reflections=Array(7).fill(s.reflections[0]),
 s=>s.reflections.push(structuredClone(s.reflections[0])),s=>s.reflections[0].note='',
 s=>s.reflections[0].note='a'.repeat(1001),s=>s.reflections[0].note='a\0b',
 s=>s.reflections[0].reference.recording.sha256='0'.repeat(64),s=>s.reflections[0].reference.newlyObserved.leftRegions++,
 s=>s.reflections[0].reference.end.frameIndex=Number(s.reflections[0].reference.end.frameIndex),
 s=>s.reflections.push({schema:data.reflectionSchema,reference:null,note:'Bad later entry'})];
for(const change of changes){const value=structuredClone(valid);change(value);
 await openFile(reference(JSON.stringify(value)),'open-notebook');check(snapshot()===before,'rejected notebook partially committed');
 check($('notebook-status').textContent.includes('does not match'),'invalid notebook accepted');}
for(const source of ['null','[]','{bad json']){
 await openFile(reference(source),'open-notebook');check(snapshot()===before,'malformed notebook changed view or entries');
 check(!$('notebook-status').textContent.startsWith('Opened notebook'),'malformed notebook accepted');}
let read=false;const oversized=new File(['x'.repeat(64*1024+1)],'large.json');oversized.text=()=>{read=true;throw new Error('must not read');};
await openFile(oversized,'open-notebook');check(!read&&snapshot()===before,'oversized notebook read or committed');
const maximum=structuredClone(valid);maximum.reflections=Array.from({length:6},(_,index)=>({...structuredClone(valid.reflections[0]),note:index===0?'🙂'.repeat(500):String(index).repeat(1000)}));
const source=JSON.stringify(maximum),bytes=new TextEncoder().encode(source).length;
await openFile(new File([source+' '.repeat(64*1024-bytes)],'maximum.json'),'open-notebook');
check(saved().reflections.length===6&&$('keep-reflection').disabled,'maximum notebook or UTF-16 note rejected');
const full=snapshot(),hidden=new File(['x'],'misreported.json');hidden.text=()=>Promise.resolve(source+' '.repeat(64*1024));
await openFile(hidden,'open-notebook');check(snapshot()===full&&$('notebook-status').textContent.includes('64 KiB'),'actual text budget ignored');
let singleRead=false;const single=new File(['x'.repeat(16*1024+1)],'single.json');single.text=()=>{singleRead=true;throw new Error('must not read');};
await openFile(single);check(!singleRead,'notebook widened ordinary reference import cap');
''')

    def test_actual_browser_notebook_imports_share_authority_with_edits_and_other_files(self):
        self.browser(self.journey(), _IMPORT_HARNESS + r'''
function saved(){return JSON.parse(decodeURIComponent($('save-notebook').getAttribute('href').split(',')[1]));}
function write(note){$('reflection-note').value=note;$('reflection-note').dispatchEvent(new Event('input'));}
write('First kept note');$('keep-reflection').click();const original=saved();
const incoming=structuredClone(original);incoming.reflections[0].note='Incoming notebook';const source=JSON.stringify(incoming);
let finish;const slow=new File([source],'slow.json');slow.text=()=>new Promise(resolve=>{finish=resolve;});
const pending=openFile(slow,'open-notebook');write('Manual edit wins');
const feedback=$('notebook-status').textContent;finish(source);await pending;
check(JSON.stringify(saved())===JSON.stringify(original)&&$('reflection-note').value==='Manual edit wins'&&$('notebook-status').textContent===feedback,'late notebook overwrote editing');
let release;const delayed=new File([source],'delayed.json');delayed.text=()=>new Promise(resolve=>{release=resolve;});
const old=openFile(delayed,'open-notebook');$('keep-reflection').click();const kept=JSON.stringify(saved());release(source);await old;
check(JSON.stringify(saved())===kept&&saved().reflections.length===2,'late notebook overwrote kept entry');
let oldBookmark;const bookmark=JSON.stringify({schema:data.bookmarkSchema,recording:data.recording,bookmark:data.events[74]});
const late=new File([bookmark],'old-bookmark.json');late.text=()=>new Promise(resolve=>{oldBookmark=resolve;});
const stale=openFile(late);const view=$('cursor').value;await openFile(reference(source),'open-notebook');
oldBookmark(bookmark);await stale;
check($('cursor').value===view&&saved().reflections[0].note==='Incoming notebook','old bookmark undid notebook import');
let fail;const broken=new File(['x'],'broken-notebook.json');broken.text=()=>new Promise((resolve,reject)=>{fail=reject;});
const error=openFile(broken,'open-notebook');await openFile(reference(bookmark));const latest=$('notebook-status').textContent;
fail(new Error('old failure'));await error;check($('notebook-status').textContent===latest&&$('cursor').value==='74','stale notebook error replaced newer file feedback');
let last;const lastFile=new File([source],'last.json');lastFile.text=()=>new Promise(resolve=>{last=resolve;});
const removing=openFile(lastFile,'open-notebook');$('notebook-list').querySelector('.notebook-remove').click();last(source);await removing;
check(!$('save-notebook').hasAttribute('href')&&$('notebook-list').children.length===0,'late notebook resurrected removed entries');
''')

    def test_actual_browser_notebook_checks_export_budget_before_keeping(self):
        journey = self.journey()
        journey['firstVisits'][0]['region'] = 'x' * 10000
        self.browser(journey, _IMPORT_HARNESS + r'''
const moment=data.events.find(event=>event.label.length===10000);$('cursor').value=moment.id;$('cursor').dispatchEvent(new Event('input'));
let rejected=false;
for(let index=0;index<6;index++){
 $('reflection-note').value=String(index)+'\x01'.repeat(999);$('reflection-note').dispatchEvent(new Event('input'));
 const before=$('save-notebook').getAttribute('href');$('keep-reflection').click();
 if($('notebook-status').textContent.includes('64 KiB')){rejected=true;check($('save-notebook').getAttribute('href')===before,'oversized candidate partially kept');}
 if($('save-notebook').hasAttribute('href'))check(new TextEncoder().encode(decodeURIComponent($('save-notebook').getAttribute('href').split(',')[1])).length<=64*1024,'unreopenable notebook exported');
}
check(rejected,'export byte budget not exercised');
// A compact import may fit while its canonical downloadable form does not.
const original=$('save-notebook').getAttribute('href');
const entry=JSON.parse(decodeURIComponent(original.split(',')[1])).reflections[0];
function candidate(length){return {schema:data.notebookSchema,recording:data.recording,
 reflections:Array.from({length:6},(_,index)=>({...structuredClone(entry),note:String(index)+'x'.repeat(length)}))};}
let low=0,high=999;
while(low<high){const middle=Math.ceil((low+high)/2);
 if(new TextEncoder().encode(JSON.stringify(candidate(middle))).length<=64*1024)low=middle;else high=middle-1;}
const oversized=candidate(low),compact=JSON.stringify(oversized);
check(new TextEncoder().encode(compact).length<=64*1024&&new TextEncoder().encode(JSON.stringify(oversized,null,2)).length>64*1024,'canonical expansion boundary not exercised');
await openFile(new File([compact],'compact.json'),'open-notebook');
check($('save-notebook').getAttribute('href')===original&&$('notebook-status').textContent.includes('export exceeds'),'oversized canonical notebook committed');
''')

    def test_actual_browser_notebook_updates_at_capacity_and_preserves_other_entries(self):
        journey = self.journey()
        journey['recording']['sessionId'] = (1 << 64) - 1
        journey['firstVisits'][0]['frameIndex'] = (1 << 64) - 1
        self.browser(journey, _IMPORT_HARNESS + r'''
function select(index){$('cursor').value=index;$('cursor').dispatchEvent(new Event('input'));}
function write(note){$('reflection-note').value=note;$('reflection-note').dispatchEvent(new Event('input'));}
function saved(){return JSON.parse(decodeURIComponent($('save-notebook').getAttribute('href').split(',')[1]));}
const moment=data.events.find(event=>event.frameIndex==='18446744073709551615');
for(let index=0;index<6;index++){write('');select(index===0?moment.id:index);write('Kept note '+index);$('keep-reflection').click();}
check(saved().reflections.length===6&&$('keep-reflection').disabled,'capacity setup failed');
const original=saved(),others=JSON.stringify(original.reflections.slice(1));
$('notebook-list').querySelector('.notebook-open').click();
check($('update-notebook-reflection').disabled,'unchanged draft offers an update');
const hostile='Edited note ✨ <img src=x onerror="window.__editPwned=true">';write(hostile);select(74);
check(JSON.stringify(saved())===JSON.stringify(original),'typing silently changed saved entry');
check(!$('update-notebook-reflection').disabled,'full notebook blocks replacement');
$('update-notebook-reflection').click();
check(saved().reflections.length===6&&saved().reflections[0].note===hostile,'update appended or lost note');
check(saved().recording.sessionId==='18446744073709551615'&&saved().reflections[0].reference.bookmark.frameIndex===moment.frameIndex,'update rounded identity');
check(JSON.stringify(saved().reflections.slice(1))===others,'update changed another entry');
check($('update-notebook-reflection').disabled,'accepted update remains dirty');
select(0);$('pin-start').click();select(74);$('attach-reflection').click();write('Explicit interval rewrite');
$('update-notebook-reflection').click();
check(saved().reflections[0].reference.schema===data.intervalSchema,'explicit attachment not updated');
const interval=JSON.parse(decodeURIComponent($('save-interval').getAttribute('href').split(',')[1]));
check(JSON.stringify(saved().reflections[0].reference)===JSON.stringify(interval),'updated interval summary differs from admitted reference');
check(JSON.stringify(saved().reflections.slice(1))===others&&saved().reflections.length===6,'interval update changed other entries');
check(window.__editPwned===undefined&&!document.querySelector('img'),'updated text executed markup');
''')

    def test_actual_browser_notebook_edit_association_survives_shifts_and_clears_on_replacement(self):
        self.browser(self.journey(), _IMPORT_HARNESS + r'''
function write(note){$('reflection-note').value=note;$('reflection-note').dispatchEvent(new Event('input'));}
function saved(){return JSON.parse(decodeURIComponent($('save-notebook').getAttribute('href').split(',')[1]));}
for(const note of ['A','B','C']){write(note);$('keep-reflection').click();}
const initial=saved();$('notebook-list').querySelectorAll('.notebook-open')[2].click();
$('notebook-list').querySelector('.notebook-remove').click();write('C updated after index shift');$('update-notebook-reflection').click();
check(saved().reflections[0].note==='B'&&saved().reflections[1].note==='C updated after index shift','index shift redirected update');
const draft=$('save-reflection').getAttribute('href');$('notebook-list').querySelectorAll('.notebook-remove')[1].click();
check($('update-notebook-reflection').disabled&&$('detach-notebook-reflection').disabled&&$('save-reflection').getAttribute('href')===draft,'removing edited entry lost draft or left stale association');
const remaining=JSON.stringify(saved());write('Independent draft');$('update-notebook-reflection').dispatchEvent(new Event('click'));
check(JSON.stringify(saved())===remaining,'stale update replaced remaining entry');
$('notebook-list').querySelector('.notebook-open').click();const kept=$('save-reflection').getAttribute('href');
$('detach-notebook-reflection').click();check($('save-reflection').getAttribute('href')===kept&&$('update-notebook-reflection').disabled,'stop editing changed draft');
write('Fresh draft');await openFile(reference(JSON.stringify(initial)),'open-notebook');
check($('reflection-note').value==='Fresh draft'&&$('update-notebook-reflection').disabled,'notebook replacement retained old association');
$('notebook-list').querySelectorAll('.notebook-open')[1].click();write('A');const before=JSON.stringify(saved());
$('update-notebook-reflection').click();check(JSON.stringify(saved())===before&&$('notebook-status').textContent.includes('already has'),'duplicate replacement admitted');
write('B revised');const bad=structuredClone(initial);bad.extra=true;await openFile(reference(JSON.stringify(bad)),'open-notebook');
check(!$('update-notebook-reflection').disabled,'rejected import cleared valid editing association');
await openFile(reference(JSON.stringify({schema:data.bookmarkSchema,recording:data.recording,bookmark:data.events[20]})));
$('update-notebook-reflection').click();check(saved().reflections[1].note==='B revised','bookmark navigation lost editing association');
await openFile(reference(JSON.stringify(initial.reflections[0])));
check($('update-notebook-reflection').disabled&&$('detach-notebook-reflection').disabled,'imported reflection inherited unrelated notebook association');
$('notebook-list').querySelector('.notebook-open').click();write('');write('A new draft');
check($('update-notebook-reflection').disabled,'cleared draft silently reattached to saved entry');
''')

    def test_actual_browser_notebook_update_enforces_byte_budget_atomically(self):
        journey = self.journey()
        journey['firstVisits'][0]['region'] = 'x' * 10000
        self.browser(journey, _IMPORT_HARNESS + r'''
function write(note){$('reflection-note').value=note;$('reflection-note').dispatchEvent(new Event('input'));}
function saved(){return JSON.parse(decodeURIComponent($('save-notebook').getAttribute('href').split(',')[1]));}
const moment=data.events.find(event=>event.label.length===10000);$('cursor').value=moment.id;$('cursor').dispatchEvent(new Event('input'));
for(let index=0;index<6;index++){write('Kept '+index);$('keep-reflection').click();}
check(saved().reflections.length===6,'byte-budget setup failed');
$('notebook-list').querySelector('.notebook-open').click();write('u'+'\x01'.repeat(999));
const before=$('save-notebook').getAttribute('href'),draft=$('save-reflection').getAttribute('href');
$('update-notebook-reflection').click();
check($('save-notebook').getAttribute('href')===before&&$('save-reflection').getAttribute('href')===draft,'oversized update partially committed');
check($('notebook-status').textContent.includes('64 KiB')&&!$('update-notebook-reflection').disabled,'budget rejection lost cause or editing association');
write('A shorter revision');$('update-notebook-reflection').click();
check(saved().reflections.length===6&&saved().reflections[0].note==='A shorter revision','valid update after rejection failed');
''')

    def test_actual_browser_notebook_update_and_detach_supersede_pending_reads(self):
        self.browser(self.journey(), _IMPORT_HARNESS + r'''
function write(note){$('reflection-note').value=note;$('reflection-note').dispatchEvent(new Event('input'));}
function saved(){return JSON.parse(decodeURIComponent($('save-notebook').getAttribute('href').split(',')[1]));}
write('Initial');$('keep-reflection').click();const incoming=saved();incoming.reflections[0].note='Older import';const source=JSON.stringify(incoming);
write('Local revision');let finish;const slow=new File([source],'slow.json');slow.text=()=>new Promise(resolve=>{finish=resolve;});
const pending=openFile(slow,'open-notebook');$('update-notebook-reflection').click();
const committed=$('save-notebook').getAttribute('href'),feedback=$('notebook-status').textContent;finish(source);await pending;
check($('save-notebook').getAttribute('href')===committed&&saved().reflections[0].note==='Local revision'&&$('notebook-status').textContent===feedback,'late import undid committed update');
let fail;const broken=new File(['x'],'broken.json');broken.text=()=>new Promise((resolve,reject)=>{fail=reject;});
const old=openFile(broken,'open-notebook');$('detach-notebook-reflection').click();const detached=$('notebook-status').textContent;
fail(new Error('late error'));await old;
check($('notebook-status').textContent===detached&&$('update-notebook-reflection').disabled&&$('save-notebook').getAttribute('href')===committed,'late error undid explicit detach');
''')

    def test_actual_browser_notebook_mutations_prepare_export_once(self):
        self.browser(self.journey(), _IMPORT_HARNESS + r'''
function write(note){$('reflection-note').value=note;$('reflection-note').dispatchEvent(new Event('input'));}
function source(){return decodeURIComponent($('save-notebook').getAttribute('href').split(',')[1]);}
write('First snapshot');
const stringify=JSON.stringify;let preparations=0;
JSON.stringify=function(value,...args){if(value?.schema===data.notebookSchema)preparations++;return stringify.call(JSON,value,...args);};
function once(action,label){preparations=0;action();check(preparations===1,label+' did not prepare exactly one canonical export');
 const exported=source();check(exported===stringify(JSON.parse(exported),null,2),label+' did not publish its canonical bytes');}
once(()=>$('keep-reflection').click(),'Keep');
preparations=0;$('keep-reflection').click();check(preparations===0,'duplicate keep prepared rejected work');
write('Updated snapshot');once(()=>$('update-notebook-reflection').click(),'Update');
write('Second snapshot');once(()=>$('keep-reflection').click(),'Second keep');
const draft=$('save-reflection').getAttribute('href');
once(()=>$('notebook-list').querySelector('.notebook-remove').click(),'Remove');
check($('save-reflection').getAttribute('href')===draft,'publication refactor changed draft');
const expected=source();preparations=0;
await openFile(new File([expected],'notebook.json'),'open-notebook');
check(preparations===1&&source()===expected,'Import rebuilt or changed the admitted export');
preparations=0;
for(let index=0;index<5;index++){$('cursor').value=index;$('cursor').dispatchEvent(new Event('input'));}
check(preparations===0&&source()===expected,'navigation rebuilt unchanged notebook');
$('notebook-list').querySelector('.notebook-remove').click();
check(preparations===0&&!$('save-notebook').hasAttribute('href'),'empty notebook prepared a fictitious export');
JSON.stringify=stringify;
''')

    def test_actual_browser_navigation_reuses_unchanged_reflection_projection(self):
        self.browser(self.journey(), r'''
const $=id=>document.getElementById(id),data=JSON.parse($('review-data').textContent);
function check(value,message){if(!value)throw new Error(message);}
function select(index){$('cursor').value=index;$('cursor').dispatchEvent(new Event('input'));}
$('reflection-note').value='Keep this attached.';$('reflection-note').dispatchEvent(new Event('input'));
const link=$('save-reflection'),original=link.getAttribute('href');
const observer=new MutationObserver(()=>{});
observer.observe(link,{attributes:true,attributeFilter:['href','download','aria-disabled']});
const stringify=JSON.stringify;let serializations=0;
JSON.stringify=function(...args){serializations++;return stringify.apply(JSON,args);};
for(let index=0;index<data.events.length;index++)select(index);
JSON.stringify=stringify;
check(link.getAttribute('href')===original,'navigation changed pinned reflection');
check(serializations===data.events.length,'navigation serialized more than its selected bookmark');
check(observer.takeRecords().length===0,'navigation rewrote unchanged reflection export');
$('reflection-note').value='Changed note';$('reflection-note').dispatchEvent(new Event('input'));
check(link.getAttribute('href')!==original,'note edit retained stale export');
check(JSON.parse(decodeURIComponent(link.getAttribute('href').split(',')[1])).note==='Changed note','edited note missing');
select(0);$('pin-start').click();select(data.events.length-1);$('attach-reflection').click();
const interval=link.getAttribute('href');observer.takeRecords();
for(let index=0;index<data.events.length;index++)select(index);
check(link.getAttribute('href')===interval&&observer.takeRecords().length===0,'navigation rebuilt pinned interval reflection');
check(JSON.parse(decodeURIComponent(interval.split(',')[1])).reference.schema===data.intervalSchema,'interval attachment lost');
$('reflection-note').value='';$('reflection-note').dispatchEvent(new Event('input'));
check(!link.hasAttribute('href')&&$('show-reflection').disabled,'cleared draft retained cached reference');
observer.disconnect();
''')


_IMPORT_HARNESS = r'''
const $=id=>document.getElementById(id),data=JSON.parse($('review-data').textContent);
function check(value,message){if(!value)throw new Error(message);}
function reference(source){const file=new File([source],'bookmark.json');file.text=()=>Promise.resolve(source);return file;}
async function openFile(file,inputId='open-bookmark'){
 const input=$(inputId),transfer=new DataTransfer();transfer.items.add(file);input.files=transfer.files;
 // Capture the real file-read promise while leaving the page's event listener,
 // size gate, parser and selection logic in control.
 const read=file.text.bind(file);let complete;
 file.text=()=>{const pending=read();complete=pending;return pending;};
 input.dispatchEvent(new Event('change'));
 if(complete){try{await complete;}catch(error){}await Promise.resolve();}
}
'''


if __name__ == "__main__":
    unittest.main()
