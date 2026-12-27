import json,pathlib
for bundle in pathlib.Path(".").glob("*-all-candidates.jsonl"):
    for line in bundle.open():
        row=json.loads(line); path=pathlib.Path(row["original_path"]); path.parent.mkdir(parents=True,exist_ok=True); path.write_text(row["content"])
