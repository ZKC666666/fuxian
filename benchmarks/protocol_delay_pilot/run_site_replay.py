"""每个布局编号使用独立进程。全部成功后按固定顺序汇合 CSV。"""
from concurrent.futures import ThreadPoolExecutor, as_completed
from pathlib import Path
import argparse
import subprocess
from tempfile import TemporaryDirectory


def merge(parts, output, name):
    with (output/name).open("wb") as dst:
        for i, folder in enumerate(parts):
            with (folder/name).open("rb") as src:
                header=src.readline()
                if not i:
                    expected=header
                    dst.write(header)
                if not header or header!=expected:
                    raise ValueError(folder)
                dst.write(src.read())


def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("executable",type=Path)
    parser.add_argument("output",type=Path)
    parser.add_argument("--jobs",type=int,default=6)
    args=parser.parse_args()
    args.output.mkdir(exist_ok=True,parents=True)
    with TemporaryDirectory(dir=args.output) as scratch:
        parts=[Path(scratch)/str(i) for i in range(40)]
        with ThreadPoolExecutor(max_workers=args.jobs) as pool:
            jobs={pool.submit(subprocess.run,[args.executable.resolve(),"--site-replay",part,str(i)],
                              check=True):i for i,part in reversed(list(enumerate(parts)))}
            for count,job in enumerate(as_completed(jobs),1):
                job.result()
                print(f"{count}/40 complete, index {jobs[job]}",flush=True)
        for name in ("inputs.csv","options.csv"):
            merge(parts,args.output,name)


if __name__=="__main__":
    main()
