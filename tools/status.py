#!/usr/bin/env python3
"""Makes the status page for the owner: python tools/status.py

GitHub says which features the milestone has, which are finished and which pull requests are
open. What it cannot know comes from .claude/reports/status/now.json:

{
 "headline": "One sentence: where the work stands.",
 "work": {
  "141": {"stage": "review", "note": "What happens right now."},
  "PR 149": {"stage": "review", "title": "A plain name", "note": "..."}
 },
 "size": {"20": "large", "141": "small"},
 "problems": [], "you": []
}

"work" has the issues in work, and the open pull requests that close no issue of the milestone.
Its stages are those in STAGES but the last: GitHub says what is merged. "size" is small, medium
or large, in the order in which the issues are planned, and stays in the file from one update to
the next.

The page is .claude/reports/status/index.html. Both files are ignored by git. Needs gh.
"""

import datetime
import json
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
TEMPLATE = ROOT / ".claude/templates/status.html"
FOLDER = ROOT / ".claude/reports/status"
REPO = "CallMeQwerty/Qwerty-OS"
RELEASE_BRANCH = "release/next"
DATA_TAG = '<script type="application/json" id="status">'  # the example data comes after it

# The steps of a feature, with the share of the work that is behind it then.
STAGES = [
    ("building", "Being built", 20),
    ("testing", "Tests", 50),
    ("review", "Review", 60),
    ("fixing", "Fixes", 80),
    ("ready", "Ready", 90),
    ("merged", "Merged", 100),
]
PERCENT = {key: percent for key, _, percent in STAGES}
WEIGHT = {"small": 1, "medium": 3, "large": 5}


def gh(*args):
    """What gh prints for args, as data."""
    run = subprocess.run(["gh", *args], capture_output=True, text=True, encoding="utf-8")
    if run.returncode:
        sys.exit(f"gh {' '.join(args)}: {run.stderr.strip()}")
    return json.loads(run.stdout)


def warn(text):
    print(f"warning: {text}", file=sys.stderr)


def version(name):
    return [int(n) for n in re.findall(r"\d+", name)]


def day(stamp):
    date = datetime.datetime.fromisoformat(stamp.replace("Z", "+00:00")).astimezone()
    return f"{date.day} {date:%b}"


def pull_requests(milestone):
    """The pull requests of a milestone, and every other open one but the release's."""
    fields = "number,title,state,headRefName,closingIssuesReferences"
    found = gh("pr", "list", "-R", REPO, "--state", "all", "--limit", "200",
               "--search", f'milestone:"{milestone["title"]}"', "--json", fields)
    found += gh("pr", "list", "-R", REPO, "--state", "open", "--limit", "200", "--json", fields)
    return list({pr["number"]: pr for pr in found if pr["headRefName"] != RELEASE_BRANCH}.values())


def closed_issues(pr):
    """The issues that a pull request closes."""
    return {issue["number"] for issue in pr["closingIssuesReferences"]}


def tests_on_main():
    runs = gh("run", "list", "-R", REPO, "--branch", "main", "--workflow", "CI", "--limit", "1",
              "--json", "status,conclusion")
    if not runs:
        return ""
    if runs[0]["status"] != "completed":
        return "running"
    return "passed" if runs[0]["conclusion"] == "success" else "failed"


def share(issues, now):
    """How much of a milestone is behind us, in percent, by the size of its features."""
    total = sum(weight(i, now) for i in issues)
    done = sum(weight(i, now) * percent(i, now) for i in issues)
    return int(done / total) if total else 0


def weight(issue, now):
    return WEIGHT[now["size"].get(str(issue["number"]), "small")]


def percent(issue, now):
    if issue["state"] == "CLOSED":
        return 100
    entry = now["work"].get(str(issue["number"]))
    return PERCENT[entry["stage"]] if entry else 0


def read_now():
    path = FOLDER / "now.json"
    try:
        now = json.loads(path.read_text(encoding="utf-8-sig"))
    except (OSError, ValueError) as error:
        sys.exit(f"{path}: {error}")
    if not isinstance(now, dict):
        sys.exit(f"{path}: must be an object, see the top of tools/status.py")
    for key, empty in (("headline", ""), ("work", {}), ("size", {}), ("problems", []), ("you", [])):
        if not isinstance(now.setdefault(key, empty), type(empty)):
            sys.exit(f"{path}: \"{key}\" must be like {json.dumps(empty)}")
    for name, entry in now["work"].items():
        stage = entry.get("stage") if isinstance(entry, dict) else None
        if stage not in PERCENT or stage == "merged":
            sys.exit(f"{path}: {name} needs a stage: {', '.join(list(PERCENT)[:-1])}")
    for name, size in now["size"].items():
        if size not in WEIGHT:
            sys.exit(f"{path}: the size of {name} must be one of {', '.join(WEIGHT)}")
    return now


def build(now):
    milestones = sorted(gh("api", f"repos/{REPO}/milestones?state=all&per_page=100"),
                        key=lambda m: version(m["title"]))
    issues = gh("issue", "list", "-R", REPO, "--state", "all", "--limit", "1000",
                "--json", "number,title,state,closedAt,milestone")
    current = next((m for m in milestones if m["state"] == "open"), milestones[-1])
    prs = pull_requests(current)

    def of(milestone):
        return sorted((i for i in issues if (i["milestone"] or {}).get("title") == milestone["title"]),
                      key=lambda i: i["number"])

    def row(issue):
        pulls = [p["number"] for p in prs if issue["number"] in closed_issues(p)
                 and p["state"] != "CLOSED"]
        return {"number": issue["number"], "kind": "issues", "title": issue["title"],
                "size": now["size"].get(str(issue["number"]), ""),
                "pr": max(pulls, default=None)}

    mine = of(current)
    work, finished, following = [], [], []
    left = dict(now["work"])
    for issue in mine:
        entry = left.pop(str(issue["number"]), None)
        item = row(issue)
        if str(issue["number"]) not in now["size"]:
            warn(f"issue {issue['number']} has no size, counted as small")
        if issue["state"] == "CLOSED":
            if entry:
                warn(f"issue {issue['number']} is closed, take it out of \"work\"")
            finished.append((issue["closedAt"], {**item, "date": day(issue["closedAt"])}))
        elif entry:
            work.append({**item, "stage": entry["stage"], "percent": PERCENT[entry["stage"]],
                         "note": entry.get("note", "")})
        else:
            if item["pr"]:
                warn(f"PR {item['pr']} is open for issue {issue['number']}, which is not in \"work\"")
            following.append(item)
    numbers = {issue["number"] for issue in mine}
    for pr in prs:
        if pr["state"] != "OPEN" or closed_issues(pr) & numbers:
            continue
        entry = left.pop(f"PR {pr['number']}", None)
        if not entry:
            warn(f"PR {pr['number']} is open and closes no issue of {current['title']}, "
                 "but is not in \"work\"")
            continue
        work.append({"number": pr["number"], "kind": "pull", "pr": pr["number"], "size": "",
                     "title": entry.get("title", pr["title"]), "stage": entry["stage"],
                     "percent": PERCENT[entry["stage"]], "note": entry.get("note", "")})
    for name in left:
        warn(f"\"work\" has {name}, which is not open in {current['title']}")

    planned = list(now["size"])
    following.sort(key=lambda w: planned.index(str(w["number"]))
                   if str(w["number"]) in planned else len(planned))

    roadmap = []
    for milestone in milestones:
        state = ("current" if milestone is current else
                 "done" if milestone["state"] == "closed" else "planned")
        its = of(milestone)
        roadmap.append({
            "name": milestone["title"], "theme": theme(milestone), "state": state,
            "percent": 100 if state == "done" else share(its, now),
            "done": sum(i["state"] == "CLOSED" for i in its), "total": len(its)})
    here = next(m for m in roadmap if m["name"] == current["title"])
    time = datetime.datetime.now()
    return {
        "project": "Qwerty OS", "repo": f"https://github.com/{REPO}",
        "time": f"{time.day} {time:%B %Y, %H:%M}", "headline": now["headline"],
        "milestone": here, "tests": tests_on_main(), "stages": STAGES,
        "work": sorted(work, key=lambda w: -w["percent"]),
        "problems": now["problems"], "you": now["you"],
        "finished": [item for _, item in sorted(finished, key=lambda f: f[0], reverse=True)],
        "next": following, "roadmap": roadmap,
    }


def theme(milestone):
    """A milestone's theme: its heading in ROADMAP.md."""
    text = (ROOT / "ROADMAP.md").read_text(encoding="utf-8")
    found = re.search(rf"^## {re.escape(milestone['title'])}: (.+)$", text, re.M)
    return found.group(1) if found else ""


def main():
    sys.stdout.reconfigure(encoding="utf-8")
    status = build(read_now())
    template = TEMPLATE.read_text(encoding="utf-8")
    start = template.index(DATA_TAG) + len(DATA_TAG)
    end = template.index("</script>", start)
    data = json.dumps(status, ensure_ascii=False, indent=1).replace("<", "\\u003c")
    page = FOLDER / "index.html"
    page.write_text(f"{template[:start]}\n{data}\n{template[end:]}", encoding="utf-8")
    here = status["milestone"]
    print(f"{here['name']}: {here['percent']}%, {here['done']} of {here['total']} finished; "
          f"tests on main: {status['tests']}")
    for item in status["work"]:
        print(f"  {item['percent']:3}% {item['title']} ({item['stage']})")
    print(page)


if __name__ == "__main__":
    main()
