import csv
import sys
from pathlib import Path
D=Path(__file__).resolve().parent
sys.path.insert(0,str(D.parent))
import run
run.D=D
jobs=[("fresh",policy,workload,seed)
      for workload in run.sources["fresh"]
      for seed in (190021,190022,190023)
      for policy in ("audit3072","probe3072")]
run.run(jobs,"censoring")
