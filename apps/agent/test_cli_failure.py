"""Verify persisted reply status after two failed one-shot CLI invocations."""
import json
import os
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile

with tempfile.TemporaryDirectory() as tmp:
    root = Path(tmp)
    config = json.loads(Path("config/llm.api.machina.json").read_text())
    config["backends"]["openai_api"].update(
        base_url="http://127.0.0.1:1/v1", api_key_env="", require_api_key=False,
        connect_timeout_ms=500, timeout_ms=1000,
    )
    model = root / "model.json"
    model.write_text(json.dumps(config))
    env = dict(os.environ, SIMULACRUM_AGENT_STORAGE=tmp, NO_PROXY="*", no_proxy="*")
    for attempt in (1, 2):
        result = subprocess.run([sys.argv[1], str(model), "Halo"], env=env,
                                capture_output=True, text=True, timeout=5)
        if result.returncode != 1 or "Generasi Speaker gagal" not in result.stderr:
            raise RuntimeError(f"Unexpected CLI result: {result.returncode} {result.stderr}")
        db = sqlite3.connect((root / "voluntas/agenda.sqlite").as_uri() + "?mode=ro", uri=True)
        rows = db.execute("SELECT status FROM voluntas_items WHERE summary='Respond to user'").fetchall()
        db.close()
        # IntentionStatus::Cancelled = 6
        if rows != [(6,)] * attempt:
            raise AssertionError(f"Expected {attempt} cancelled replies, got {rows}")
