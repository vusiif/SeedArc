#!/usr/bin/env bash
# India, 2026-12-12: DES-003 P5 measurement, then the sevenzip-levels-r1 India round, one after the
# other in one exclusive task (research/experiments/20261212-p5-extract-jobs-main-001 and
# 20261212-sevenzip-levels-india-main-001). Each part works in its own subdirectory and writes its
# own results subdirectory; a failure of the first does not stop the second.
set -uo pipefail
cd "$TASK_WORK"
R="$TASK_RESULTS"
final=0
mkdir -p p5 sz "$R/p5" "$R/sevenzip"
cp task.sh "$R/task.sh"
cp source.zip 7zz p5_task.py p5_run.py p5/
cp source.zip 7zz sz_task.py run.py sz/
echo "== p5 from $(date -u +%T)"
code=0
( cd p5 && TASK_WORK="$TASK_WORK/p5" TASK_RESULTS="$R/p5" python3 -I -B p5_task.py ) || code=$?
echo "p5 exit $code"; [ "$code" = 0 ] || final=1
rm -rf p5
echo "== sevenzip from $(date -u +%T)"
code=0
( cd sz && TASK_WORK="$TASK_WORK/sz" TASK_RESULTS="$R/sevenzip" python3 -I -B sz_task.py india ) || code=$?
echo "sevenzip exit $code"; [ "$code" = 0 ] || final=1
rm -rf sz
echo "== done $(date -u +%T) final=$final"
exit $final
