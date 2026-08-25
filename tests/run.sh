#!/usr/bin/env bash
set -euo pipefail

binary=${1:?binary path required}
root=$(mktemp -d)
trap 'rm -rf "$root"' EXIT
mkdir -p "$root/state" "$root/config" "$root/backend" "$root/bin"
chmod 700 "$root/state" "$root/config" "$root/backend"
cat >"$root/backend/workspaces.json" <<'JSON'
[{"id":1,"name":"1","windows":1},{"id":2,"name":"2","windows":0},{"id":3,"name":"3","windows":0},{"id":4,"name":"4","windows":0}]
JSON
printf '1\n' >"$root/backend/current"
cat >"$root/bin/hyprctl" <<'SH'
#!/usr/bin/env bash
set -euo pipefail
case "${1-} ${2-}" in
  '-j workspaces') cat "$SW_FAKE_BACKEND/workspaces.json" ;;
  '-j monitors')
    python - "$SW_FAKE_BACKEND/workspaces.json" "$SW_FAKE_BACKEND/current" <<'PY'
import json,sys
items=json.load(open(sys.argv[1])); current=open(sys.argv[2]).read().strip()
match=next(x for x in items if x['name']==current)
print(json.dumps([{'focused':True,'activeWorkspace':{'id':match['id'],'name':match['name']}}]))
PY
    ;;
  'dispatch workspace')
    target=${3:?target}
    python - "$SW_FAKE_BACKEND/workspaces.json" "$SW_FAKE_BACKEND/current" "$target" <<'PY'
import json,sys
path,current,target=sys.argv[1:]
name=target[5:] if target.startswith('name:') else target
items=json.load(open(path))
if not any(x['name']==name for x in items):
    items.append({'id':-100-len(items),'name':name,'windows':0})
open(path,'w').write(json.dumps(items))
open(current,'w').write(name+'\n')
PY
    printf 'ok\n'
    ;;
  'reload '|'reload') printf 'reload\n' >>"$SW_FAKE_BACKEND/calls" ;;
  *) exit 2 ;;
esac
SH
cat >"$root/bin/qs" <<'SH'
#!/usr/bin/env bash
set -euo pipefail
[[ ${1-} == -c && ${2-} == synapse && ${3-} == ipc && ${4-} == call && ${5-} == synapse ]]
case ${6-} in
  workspaceOverview)
    : >"$SW_FAKE_BACKEND/overview-open"
    printf 'show\n' >>"$SW_FAKE_BACKEND/overview"
    printf 'ok\n'
    ;;
  workspaceOverviewClose)
    rm -f "$SW_FAKE_BACKEND/overview-open"
    printf 'hide\n' >>"$SW_FAKE_BACKEND/overview"
    printf 'ok\n'
    ;;
  workspaceOverviewCloseIfOpen)
    if [[ -e $SW_FAKE_BACKEND/overview-open ]]; then
      rm -f "$SW_FAKE_BACKEND/overview-open"
      printf 'dismiss\n' >>"$SW_FAKE_BACKEND/overview"
      printf 'closed\n'
    else
      printf 'not-open\n'
    fi
    ;;
  workspaceTransition)
    [[ ${7-} == up || ${7-} == down ]]
    [[ ${8-} == base || ${8-} == child ]]
    [[ ${9-} =~ ^[1-4]$ ]]
    if [[ ${8-} == child ]]; then [[ ${10-} =~ ^b[1-4]-c[1-9][0-9]{0,6}$ ]];
    else [[ ${10-} == - ]]; fi
    printf '%s %s %s %s\n' "$7" "$8" "$9" "${10-}" >>"$SW_FAKE_BACKEND/transitions"
    printf 'ok\n'
    ;;
  *) exit 2 ;;
esac
SH
cat >"$root/bin/Hyprland" <<'SH'
#!/usr/bin/env bash
set -euo pipefail
[[ ${1-} == --verify-config && ${2-} == -c && -f ${3-} ]]
grep -Fq 'workspace_swipe_create_new = false' "$3"
for n in 1 2 3 4; do grep -Fq "workspace = $n, persistent:true" "$3"; done
SH
chmod 755 "$root/bin/hyprctl" "$root/bin/Hyprland" "$root/bin/qs"

export HOME="$root/home"
export XDG_STATE_HOME="$root/state"
export XDG_CONFIG_HOME="$root/config"
export SYNAPSE_WORKSPACES_STATE="$root/state/topology.json"
export SYNAPSE_WORKSPACES_CONFIG="$root/config/45-workspaces.conf"
export SYNAPSE_WORKSPACES_HYPRCTL="$root/bin/hyprctl"
export SYNAPSE_WORKSPACES_HYPRLAND="$root/bin/Hyprland"
export SYNAPSE_WORKSPACES_QS="$root/bin/qs"
export SW_FAKE_BACKEND="$root/backend"
export HYPRLAND_INSTANCE_SIGNATURE=test

expect_fail() { if "$@" >/dev/null 2>&1; then echo "expected failure: $*" >&2; exit 1; fi; }
expect_exit() { local wanted=$1; shift; set +e; "$@" >/dev/null 2>&1; local actual=$?; set -e; [[ $actual == "$wanted" ]] || { echo "expected exit $wanted, got $actual: $*" >&2; exit 1; }; }
json_assert() { python -c "import json,sys;j=json.load(sys.stdin);$1"; }

"$binary" --version | grep -Fqx 'synapse-workspaces 0.1.0-alpha.3'
SYNAPSE_WORKSPACES_HYPRCTL=/nonexistent "$binary" status --format json \
  | json_assert 'assert j["schema"]=="synapse.workspaces.status/v1" and j["backendAvailable"] is False and j["baseCount"]==4'
plan=$($binary plan ensure-bases --format json)
printf '%s' "$plan" | json_assert 'assert j["ready"] is True and j["changed"] is True and j["expectedRevision"]==0 and j["confirmation"]=="ensure-bases:r0"'
expect_exit 2 "$binary" apply ensure-bases --revision 0 --confirm wrong --format json
expect_exit 4 "$binary" apply ensure-bases --revision 7 --confirm ensure-bases:r0 --format json
apply=$($binary apply ensure-bases --revision 0 --confirm ensure-bases:r0 --format json)
printf '%s' "$apply" | json_assert 'assert j["schema"]=="synapse.workspaces.apply/v1" and j["applied"] is True and j["revision"]==1'
[[ $(stat -c %a "$SYNAPSE_WORKSPACES_STATE") == 600 ]]
[[ $(stat -c %a "$SYNAPSE_WORKSPACES_CONFIG") == 600 ]]
[[ $(stat -c %a "$SYNAPSE_WORKSPACES_STATE.lock") == 600 ]]
for n in 1 2 3 4; do grep -Fqx "workspace = $n, persistent:true" "$SYNAPSE_WORKSPACES_CONFIG"; done
grep -Fq 'workspace_swipe_create_new = false' "$SYNAPSE_WORKSPACES_CONFIG"
status=$($binary status --format json)
printf '%s' "$status" | json_assert 'assert j["revision"]==1 and j["backendAvailable"] is True and j["configManaged"] is True and [x["id"] for x in j["bases"]]==[1,2,3,4]'

create_plan=$($binary plan create-child --base 2 --lifetime ephemeral --format json)
printf '%s' "$create_plan" | json_assert 'assert j["ready"] is True and j["childId"]=="b2-c1" and j["confirmation"]=="create-child:b2:ephemeral:r1"'
create=$($binary apply create-child --base 2 --lifetime ephemeral --revision 1 \
  --confirm create-child:b2:ephemeral:r1 --format json)
printf '%s' "$create" | json_assert 'assert j["applied"] is True and j["revision"]==2 and j["childId"]=="b2-c1"'
[[ $(cat "$root/backend/current") == synapse-child-b2-c1 ]]
! grep -Fq 'workspace = name:synapse-child-b2-c1' "$SYNAPSE_WORKSPACES_CONFIG"
status=$($binary status --format json)
printf '%s' "$status" | json_assert 'assert j["current"]=={"kind":"child","base":2,"childId":"b2-c1"} and j["childCount"]==1'
$binary navigate up --format json | json_assert 'assert j["changed"] is True and j["target"]=="base:2" and j["visualFeedback"] is True'
[[ $(cat "$root/backend/current") == 2 ]]
$binary navigate down --format json | json_assert 'assert j["changed"] is True and j["target"]=="b2-c1" and j["visualFeedback"] is True'
printf 'up base 2 -\ndown child 2 b2-c1\n' | cmp - <(head -n 2 "$root/backend/transitions")
expect_exit 3 "$binary" plan remove-child --id b2-c1 --format json
SYNAPSE_WORKSPACES_QS=/nonexistent $binary navigate up --format json \
  | json_assert 'assert j["changed"] is True and j["target"]=="base:2" and j["visualFeedback"] is False'
remove_plan=$($binary plan remove-child --id b2-c1 --format json)
printf '%s' "$remove_plan" | json_assert 'assert j["ready"] is True and j["confirmation"]=="remove-child:b2-c1:r2"'
$binary apply remove-child --id b2-c1 --revision 2 --confirm remove-child:b2-c1:r2 --format json \
  | json_assert 'assert j["applied"] is True and j["revision"]==3'

persistent_plan=$($binary plan create-child --base 2 --lifetime persistent --format json)
printf '%s' "$persistent_plan" | json_assert 'assert j["childId"]=="b2-c2" and j["confirmation"]=="create-child:b2:persistent:r3"'
$binary apply create-child --base 2 --lifetime persistent --revision 3 \
  --confirm create-child:b2:persistent:r3 --format json \
  | json_assert 'assert j["applied"] is True and j["revision"]==4'
grep -Fq 'workspace = name:synapse-child-b2-c2, persistent:true' "$SYNAPSE_WORKSPACES_CONFIG"
$binary activate base:4 --format json | json_assert 'assert j["changed"] is True and j["target"]=="base:4"'
$binary activate b2-c2 --format json | json_assert 'assert j["target"]=="b2-c2"'
$binary navigate up --format json >/dev/null
python - "$root/backend/workspaces.json" <<'PY'
import json,sys
path=sys.argv[1]; items=json.load(open(path))
for item in items:
    if item['name']=='synapse-child-b2-c2': item['windows']=1
open(path,'w').write(json.dumps(items))
PY
expect_exit 3 "$binary" plan remove-child --id b2-c2 --format json
python - "$root/backend/workspaces.json" <<'PY'
import json,sys
path=sys.argv[1]; items=json.load(open(path))
for item in items:
    if item['name']=='synapse-child-b2-c2': item['windows']=0
open(path,'w').write(json.dumps(items))
PY
$binary plan remove-child --id b2-c2 --format json \
  | json_assert 'assert j["ready"] is True and j["confirmation"]=="remove-child:b2-c2:r4"'
$binary apply remove-child --id b2-c2 --revision 4 --confirm remove-child:b2-c2:r4 --format json \
  | json_assert 'assert j["applied"] is True and j["revision"]==5'
! grep -Fq 'synapse-child' "$SYNAPSE_WORKSPACES_CONFIG"

$binary navigate up --format json | json_assert 'assert j["changed"] is False and j["reason"]=="boundary"'
$binary overview show --format json | json_assert 'assert j["action"]=="overview" and j["state"]=="visible"'
$binary overview dismiss --format json | json_assert 'assert j["state"]=="hidden" and j["changed"] is True'
expect_exit 1 "$binary" overview dismiss --format json
$binary overview show --format json >/dev/null
$binary overview hide --format json | json_assert 'assert j["state"]=="hidden"'
printf 'show\ndismiss\nshow\nhide\n' | cmp - "$root/backend/overview"
SYNAPSE_WORKSPACES_QS=/nonexistent expect_exit 3 "$binary" overview show
expect_fail "$binary" activate base:5
expect_fail "$binary" status --format yaml
expect_fail "$binary" plan create-child --base 0 --lifetime ephemeral
expect_fail "$binary" plan remove-child --id '../bad'
cp "$SYNAPSE_WORKSPACES_STATE" "$root/state/good.json"
rm "$SYNAPSE_WORKSPACES_STATE"
ln -s "$root/state/good.json" "$SYNAPSE_WORKSPACES_STATE"
expect_fail "$binary" status --format json
rm "$SYNAPSE_WORKSPACES_STATE"
printf '{bad' >"$SYNAPSE_WORKSPACES_STATE"
expect_fail "$binary" status --format json
cp "$root/state/good.json" "$SYNAPSE_WORKSPACES_STATE"
printf 'trailing' >>"$SYNAPSE_WORKSPACES_STATE"
expect_fail "$binary" status --format json
rm "$SYNAPSE_WORKSPACES_STATE"
ln -s "$root/state" "$root/state-link"
SYNAPSE_WORKSPACES_STATE="$root/state-link/topology.json" expect_fail "$binary" status --format json
expect_fail "$binary" status --base 2
expect_fail "$binary" plan ensure-bases --revision 5
expect_fail "$binary" activate base:1 --id ignored

echo 'synapse-workspaces tests: PASS'
