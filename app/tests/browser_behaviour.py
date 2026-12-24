"""Asks Chrome the questions of browser_behaviour.js and writes its answers to
browser_behaviour.json (for script_test). Run it after changing the questions:
python browser_behaviour.py <chrome> <jquery.min.js 3.7.1>"""
import html, json, pathlib, re, subprocess, sys, tempfile

here = pathlib.Path(__file__).resolve().parent
chrome, jquery = sys.argv[1], pathlib.Path(sys.argv[2])
with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as work:
    script = (here / "browser_behaviour.js").read_text(encoding="utf-8")
    page = pathlib.Path(work, "page.html")
    page.write_text(
        '<!DOCTYPE html><html><head><meta charset="utf-8"></head><body>'
        f"<script>{jquery.read_text(encoding='utf-8')}</script><script>{script}\n"
        "const answers = JSON.stringify(browserBehaviour());"
        "document.body.innerHTML = '<pre></pre>'; document.querySelector('pre').textContent = `BEGIN${answers}END`;"
        "</script></body></html>", encoding="utf-8")
    done = subprocess.run(
        [chrome, "--headless=new", "--disable-gpu", "--no-first-run", "--lang=en-US", f"--user-data-dir={work}/profile",
         "--virtual-time-budget=2000", "--dump-dom", page.as_uri()], capture_output=True, timeout=120)
answers = json.loads(html.unescape(re.search("(?s)BEGIN(.*)END", done.stdout.decode("utf-8"))[1]))
# (inside a <script>, "</" could end it)
text = json.dumps(answers, ensure_ascii=False, indent=1).replace("</", "<\\/")
(here / "browser_behaviour.json").write_text(text + "\n", encoding="utf-8", newline="\n")
print(len(answers), "answers")
