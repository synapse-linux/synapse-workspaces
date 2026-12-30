#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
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
cat >"$root/backend/activewindow.json" <<'JSON'
{"address":"0xabc123","mapped":true,"hidden":false,"pinned":false,"workspace":{"id":1,"name":"1"},"pid":4242,"fullscreen":0,"fullscreenClient":0,"stableId":"stable-test-1"}
JSON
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
  '-j activewindow') cat "$SW_FAKE_BACKEND/activewindow.json" ;;
  '-j clients')
    if [[ -e $SW_FAKE_BACKEND/clients-malformed ]]; then printf '{bad\n'
    elif [[ -e $SW_FAKE_BACKEND/clients-duplicate ]]; then python - "$SW_FAKE_BACKEND/activewindow.json" <<'PY'
import json,sys
value=json.load(open(sys.argv[1])); print(json.dumps([value,value]))
PY
    elif [[ -e $SW_FAKE_BACKEND/clients.json ]]; then cat "$SW_FAKE_BACKEND/clients.json"
    elif [[ -e $SW_FAKE_BACKEND/window-closed ]]; then printf '[]\n'
    else python - "$SW_FAKE_BACKEND/activewindow.json" <<'PY'
import json,sys
value=json.load(open(sys.argv[1])); print(json.dumps([value] if value.get('address') else []))
PY
    fi
    ;;
  'dispatch hl.dsp.no_op()')
    [[ -e $SW_FAKE_BACKEND/native-lua ]]
    printf 'lua-probe\n' >>"$SW_FAKE_BACKEND/calls"
    printf 'ok\n'
    ;;
  'dispatch hl.'*)
    [[ -e $SW_FAKE_BACKEND/native-lua ]]
    expression=${2:?expression}
    if [[ -e $SW_FAKE_BACKEND/native-reject-move && $expression == hl.dsp.window.move\(* ]]; then
      printf 'dispatcher rejected\n'
      exit 0
    fi
    python - "$SW_FAKE_BACKEND/workspaces.json" "$SW_FAKE_BACKEND/current" \
      "$SW_FAKE_BACKEND/activewindow.json" "$SW_FAKE_BACKEND/calls" \
      "$SW_FAKE_BACKEND/fail-fullscreen" "$expression" <<'PY'
import json,re,sys
workspaces_path,current_path,window_path,calls_path,fail_path,expression=sys.argv[1:]
workspaces=json.load(open(workspaces_path)); window=json.load(open(window_path))
workspace=re.fullmatch(r'hl\.dsp\.focus\(\{ workspace = "([^"]+)" \}\)',expression)
move=re.fullmatch(r'hl\.dsp\.window\.move\(\{ workspace = "([^"]+)", follow = false, window = "address:(0x[0-9A-Fa-f]+)" \}\)',expression)
focus=re.fullmatch(r'hl\.dsp\.focus\(\{ window = "address:(0x[0-9A-Fa-f]+)" \}\)',expression)
fullscreen=re.fullmatch(r'hl\.dsp\.window\.fullscreen\(\{ mode = "fullscreen", action = "(set|unset)", window = "address:(0x[0-9A-Fa-f]+)" \}\)',expression)
if workspace:
    target=workspace.group(1); name=target[5:] if target.startswith('name:') else target
    match=next((x for x in workspaces if x['name']==name),None)
    if match is None:
        match={'id':-100-len(workspaces),'name':name,'windows':0}; workspaces.append(match)
    open(current_path,'w').write(name+'\n')
elif move:
    target,address=move.groups(); assert address==window['address']
    name=target[5:] if target.startswith('name:') else target
    source=window['workspace']['name']
    for item in workspaces:
        if item['name']==source: item['windows']=max(0,item['windows']-1)
    match=next((x for x in workspaces if x['name']==name),None)
    if match is None:
        match={'id':-100-len(workspaces),'name':name,'windows':0}; workspaces.append(match)
    match['windows']+=1
    workspaces=[x for x in workspaces if x['windows'] or not x['name'].startswith('synapse-child-') or x['name']==name]
    window['workspace']={'id':match['id'],'name':match['name']}
elif focus:
    assert focus.group(1)==window['address']
elif fullscreen:
    action,address=fullscreen.groups(); assert address==window['address']
    if action=='set' and __import__('os').path.exists(fail_path): raise SystemExit(1)
    value=2 if action=='set' else 0
    window['fullscreen']=value; window['fullscreenClient']=value
else:
    raise SystemExit(2)
open(workspaces_path,'w').write(json.dumps(workspaces))
open(window_path,'w').write(json.dumps(window))
with open(calls_path,'a') as stream: stream.write('lua '+expression+'\n')
print('ok')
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
  'dispatch movetoworkspacesilent')
    target=${3:?target}
    python - "$SW_FAKE_BACKEND/workspaces.json" "$SW_FAKE_BACKEND/activewindow.json" "$target" <<'PY'
import json,sys
path,window_path,target=sys.argv[1:]
workspace,selector=target.rsplit(',',1)
window=json.load(open(window_path))
assert selector == 'address:'+window['address']
name=workspace[5:] if workspace.startswith('name:') else workspace
items=json.load(open(path)); source=window['workspace']['name']
for item in items:
    if item['name']==source: item['windows']=max(0,item['windows']-1)
match=next((x for x in items if x['name']==name),None)
if match is None:
    match={'id':-100-len(items),'name':name,'windows':0}; items.append(match)
match['windows']+=1
items=[x for x in items if x['windows'] or not x['name'].startswith('synapse-child-') or x['name']==name]
window['workspace']={'id':match['id'],'name':match['name']}
open(path,'w').write(json.dumps(items)); open(window_path,'w').write(json.dumps(window))
PY
    printf 'move %s\n' "$target" >>"$SW_FAKE_BACKEND/calls"
    printf 'ok\n'
    ;;
  'dispatch focuswindow')
    selector=${3:?selector}
    python - "$SW_FAKE_BACKEND/activewindow.json" "$selector" <<'PY'
import json,sys
window=json.load(open(sys.argv[1])); assert sys.argv[2]=='address:'+window['address']
PY
    printf 'focus\n' >>"$SW_FAKE_BACKEND/calls"
    printf 'ok\n'
    ;;
  'dispatch fullscreen')
    mode=${3:?mode}
    if [[ $mode == '0 set' && -e $SW_FAKE_BACKEND/fail-fullscreen ]]; then exit 1; fi
    python - "$SW_FAKE_BACKEND/activewindow.json" "$mode" <<'PY'
import json,sys
path,mode=sys.argv[1:]; window=json.load(open(path))
assert mode in ('0 set','0 unset')
value=2 if mode=='0 set' else 0
window['fullscreen']=value; window['fullscreenClient']=value
open(path,'w').write(json.dumps(window))
PY
    printf 'fullscreen %s\n' "$mode" >>"$SW_FAKE_BACKEND/calls"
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

"$binary" --version | grep -Fqx 'synapse-workspaces 0.1.0-alpha.7'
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
grep -Fqx 'exec-once = /usr/bin/synapse-workspaces watch --format json' "$SYNAPSE_WORKSPACES_CONFIG"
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

$binary activate base:1 --format json >/dev/null
SYNAPSE_WORKSPACES_HYPRCTL=/nonexistent expect_exit 3 \
  "$binary" plan dedicated-fullscreen --format json
cp "$root/backend/activewindow.json" "$root/backend/activewindow.initial"
printf '{bad' >"$root/backend/activewindow.json"
expect_exit 3 "$binary" plan dedicated-fullscreen --format json
cp "$root/backend/activewindow.initial" "$root/backend/activewindow.json"
cat >"$root/backend/activewindow.json" <<'JSON'
{"address":"0xabc123","mapped":true,"hidden":false,"pinned":false,"workspace":{"id":1,"name":"1"},"pid":4242,"fullscreen":0,"fullscreenClient":0,"stableId":"stable-test-1"}
JSON
dedicated_plan=$($binary plan dedicated-fullscreen --format json)
printf '%s' "$dedicated_plan" | json_assert 'assert j["ready"] is True and j["action"]=="dedicated-fullscreen" and j["operation"]=="enter" and j["base"]==1 and j["childId"]=="b1-c3" and j["lifetime"]=="ephemeral" and j["source"]=="base:1" and j["target"]=="b1-c3" and j["windowRef"].startswith("w-") and j["confirmation"]=="dedicated-fullscreen:enter:"+j["windowRef"]+":b1-c3:r5" and "arm owned close cleanup" in j["effects"] and not any(k in j for k in ("address","pid","title","class","appId"))'
window_ref=$(printf '%s' "$dedicated_plan" | python -c 'import json,sys; print(json.load(sys.stdin)["windowRef"])')
dedicated_confirm="dedicated-fullscreen:enter:${window_ref}:b1-c3:r5"
cp "$root/backend/activewindow.json" "$root/backend/activewindow.good"
python - "$root/backend/activewindow.json" <<'PY'
import json,sys
path=sys.argv[1]; value=json.load(open(path)); value['pid']+=1
open(path,'w').write(json.dumps(value))
PY
expect_exit 4 "$binary" apply dedicated-fullscreen --window-ref "$window_ref" \
  --revision 5 --confirm "$dedicated_confirm" --format json
cp "$root/backend/activewindow.good" "$root/backend/activewindow.json"
enter=$($binary apply dedicated-fullscreen --window-ref "$window_ref" \
  --revision 5 --confirm "$dedicated_confirm" --format json)
printf '%s' "$enter" | json_assert 'assert j["applied"] is True and j["revision"]==6 and j["operation"]=="enter" and j["childId"]=="b1-c3" and j["windowRef"].startswith("w-")'
python - "$SYNAPSE_WORKSPACES_STATE" "$root/backend/activewindow.json" <<'PY'
import json,sys
state=json.load(open(sys.argv[1])); window=json.load(open(sys.argv[2]))
assert state['schema']=='synapse.workspaces.state/v2'
assert state['children']==[{'id':'b1-c3','workspace':'synapse-child-b1-c3','base':1,'ordinal':3,'lifetime':'ephemeral','purpose':'dedicated-fullscreen','windowRef':state['children'][0]['windowRef']}]
assert window['workspace']['name']=='synapse-child-b1-c3' and window['fullscreen']==2
PY
$binary status --format json | json_assert 'assert j["revision"]==6 and j["childCount"]==1 and j["dedicatedFullscreen"]=={"active":True,"base":1,"childId":"b1-c3"} and j["current"]=={"kind":"child","base":1,"childId":"b1-c3"} and j["bases"][0]["children"][0]["purpose"]=="dedicated-fullscreen"'
expect_exit 3 "$binary" plan remove-child --id b1-c3 --format json
restore_plan=$($binary plan dedicated-fullscreen --format json)
printf '%s' "$restore_plan" | json_assert 'assert j["ready"] is True and j["operation"]=="exit" and j["target"]=="base:1" and j["confirmation"]=="dedicated-fullscreen:exit:"+j["windowRef"]+":b1-c3:r6"'
restore_confirm="dedicated-fullscreen:exit:${window_ref}:b1-c3:r6"
restore=$($binary apply dedicated-fullscreen --window-ref "$window_ref" \
  --revision 6 --confirm "$restore_confirm" --format json)
printf '%s' "$restore" | json_assert 'assert j["applied"] is True and j["revision"]==7 and j["operation"]=="exit" and j["childId"]=="b1-c3"'
$binary status --format json | json_assert 'assert j["revision"]==7 and j["childCount"]==0 and j["current"]=={"kind":"base","base":1} and j["dedicatedFullscreen"]=={"active":False}'
python - "$root/backend/activewindow.json" "$SYNAPSE_WORKSPACES_STATE" <<'PY'
import json,sys
window=json.load(open(sys.argv[1])); state=json.load(open(sys.argv[2]))
assert window['workspace']=={'id':1,'name':'1'} and window['fullscreen']==0
assert state['schema']=='synapse.workspaces.state/v1'
PY
failure_plan=$($binary plan dedicated-fullscreen --format json)
failure_ref=$(printf '%s' "$failure_plan" | python -c 'import json,sys; print(json.load(sys.stdin)["windowRef"])')
failure_confirm="dedicated-fullscreen:enter:${failure_ref}:b1-c4:r7"
touch "$root/backend/fail-fullscreen"
set +e
failure_result=$($binary apply dedicated-fullscreen --window-ref "$failure_ref" \
  --revision 7 --confirm "$failure_confirm" --format json)
failure_status=$?
set -e
[[ $failure_status == 1 ]]
printf '%s' "$failure_result" \
  | json_assert 'assert j["applied"] is False and j["revision"]==7 and j["reasonId"]=="synapse.workspaces.error.set-fullscreen" and j["error"]=="could not set dedicated fullscreen"'
rm "$root/backend/fail-fullscreen"
$binary status --format json | json_assert 'assert j["revision"]==7 and j["childCount"]==0 and j["current"]=={"kind":"base","base":1} and j["dedicatedFullscreen"]=={"active":False}'
python - "$root/backend/activewindow.json" <<'PY'
import json,sys
window=json.load(open(sys.argv[1])); assert window['workspace']=={'id':1,'name':'1'} and window['fullscreen']==0
PY
! grep -Fq 'synapse-child' "$SYNAPSE_WORKSPACES_CONFIG"
$binary reconcile --format json \
  | json_assert 'assert j=={"schema":"synapse.workspaces.reconcile/v1","action":"reconcile-dedicated","changed":False,"revision":7,"reason":"no-session"}'

close_plan=$($binary plan dedicated-fullscreen --format json)
close_ref=$(printf '%s' "$close_plan" | python -c 'import json,sys; print(json.load(sys.stdin)["windowRef"])')
close_confirm="dedicated-fullscreen:enter:${close_ref}:b1-c4:r7"
$binary apply dedicated-fullscreen --window-ref "$close_ref" --revision 7 \
  --confirm "$close_confirm" --format json \
  | json_assert 'assert j["applied"] is True and j["revision"]==8'
python - "$root/backend/workspaces.json" <<'PY'
import json,sys
path=sys.argv[1]; items=json.load(open(path))
for item in items:
    if item['name']=='synapse-child-b1-c4': item['windows']=0
open(path,'w').write(json.dumps(items))
PY
touch "$root/backend/window-closed"
cleanup=$($binary reconcile --format json)
printf '%s' "$cleanup" | json_assert 'assert j["changed"] is True and j["revision"]==9 and j["base"]==1 and j["childId"]=="b1-c4" and j["reason"]=="window-closed" and not any(k in j for k in ("windowRef","address","pid","title","class","appId"))'
[[ $(cat "$root/backend/current") == 1 ]]
python - "$SYNAPSE_WORKSPACES_STATE" <<'PY'
import json,sys
state=json.load(open(sys.argv[1])); assert state['schema']=='synapse.workspaces.state/v1' and state['revision']==9 and state['children']==[]
PY

python - "$root/backend/workspaces.json" "$root/backend/activewindow.json" <<'PY'
import json,sys
workspaces,window_path=sys.argv[1:]
items=[x for x in json.load(open(workspaces)) if not x['name'].startswith('synapse-child-')]
for item in items: item['windows']=1 if item['name']=='1' else item['windows']
window=json.load(open(window_path)); window['workspace']={'id':1,'name':'1'}; window['fullscreen']=0; window['fullscreenClient']=0
open(workspaces,'w').write(json.dumps(items)); open(window_path,'w').write(json.dumps(window))
PY
rm "$root/backend/window-closed"
watch_plan=$($binary plan dedicated-fullscreen --format json)
watch_ref=$(printf '%s' "$watch_plan" | python -c 'import json,sys; print(json.load(sys.stdin)["windowRef"])')
watch_confirm="dedicated-fullscreen:enter:${watch_ref}:b1-c5:r9"
$binary apply dedicated-fullscreen --window-ref "$watch_ref" --revision 9 \
  --confirm "$watch_confirm" --format json \
  | json_assert 'assert j["applied"] is True and j["revision"]==10'
mkfifo "$root/events"
SYNAPSE_WORKSPACES_EVENT_STREAM="$root/events" \
SYNAPSE_WORKSPACES_WATCH_LOCK="$root/watch.lock" \
  "$binary" watch --once --format json >"$root/watch.out" &
watch_pid=$!
sleep 0.05
SYNAPSE_WORKSPACES_WATCH_LOCK="$root/watch.lock" "$binary" status --format json \
  | json_assert 'assert j["watcherRunning"] is True'
python - "$root/backend/workspaces.json" <<'PY'
import json,sys
path=sys.argv[1]; items=json.load(open(path))
for item in items:
    if item['name']=='synapse-child-b1-c5': item['windows']=0
open(path,'w').write(json.dumps(items))
PY
touch "$root/backend/window-closed"
printf 'closewindow>>0xabc123\n' >"$root/events"
wait "$watch_pid"
python - "$root/watch.out" <<'PY'
import json,sys
items=[json.loads(x) for x in open(sys.argv[1]) if x.strip()]
assert any(x['schema']=='synapse.workspaces.reconcile/v1' and x['changed'] is True and x['revision']==11 and x['reason']=='window-closed' for x in items)
assert all('0x' not in json.dumps(x) and not any(k in x for k in ('windowRef','address','pid','title','class','appId')) for x in items)
PY
[[ $(stat -c %a "$root/watch.lock") == 600 ]]
SYNAPSE_WORKSPACES_WATCH_LOCK="$root/watch.lock" "$binary" status --format json \
  | json_assert 'assert j["watcherRunning"] is False and j["revision"]==11 and j["childCount"]==0 and j["current"]=={"kind":"base","base":1}'

python - "$root/backend/workspaces.json" "$root/backend/activewindow.json" <<'PY'
import json,sys
workspaces,window_path=sys.argv[1:]
items=[x for x in json.load(open(workspaces)) if not x['name'].startswith('synapse-child-')]
for item in items: item['windows']=1 if item['name']=='1' else item['windows']
window=json.load(open(window_path)); window['workspace']={'id':1,'name':'1'}; window['fullscreen']=0; window['fullscreenClient']=0
open(workspaces,'w').write(json.dumps(items)); open(window_path,'w').write(json.dumps(window))
PY
rm "$root/backend/window-closed"
occupied_plan=$($binary plan dedicated-fullscreen --format json)
occupied_ref=$(printf '%s' "$occupied_plan" | python -c 'import json,sys; print(json.load(sys.stdin)["windowRef"])')
occupied_confirm="dedicated-fullscreen:enter:${occupied_ref}:b1-c6:r11"
$binary apply dedicated-fullscreen --window-ref "$occupied_ref" --revision 11 \
  --confirm "$occupied_confirm" --format json >/dev/null
SYNAPSE_WORKSPACES_HYPRCTL=/nonexistent expect_exit 3 "$binary" reconcile --format json
touch "$root/backend/clients-malformed"
expect_exit 3 "$binary" reconcile --format json
rm "$root/backend/clients-malformed"
touch "$root/backend/clients-duplicate"
expect_exit 3 "$binary" reconcile --format json
rm "$root/backend/clients-duplicate"
$binary reconcile --format json \
  | json_assert 'assert j["changed"] is False and j["revision"]==12 and j["childId"]=="b1-c6" and j["reason"]=="session-active"'
python - "$root/backend/workspaces.json" "$root/backend/activewindow.json" <<'PY'
import json,sys
workspaces,window_path=sys.argv[1:]; items=json.load(open(workspaces)); window=json.load(open(window_path))
for item in items:
    if item['name']=='synapse-child-b1-c6': item['windows']=0
    if item['name']=='1': item['windows']=1
window['workspace']={'id':1,'name':'1'}
open(workspaces,'w').write(json.dumps(items)); open(window_path,'w').write(json.dumps(window))
PY
set +e
moved=$($binary reconcile --format json)
moved_rc=$?
set -e
[[ $moved_rc == 4 ]]
printf '%s' "$moved" | json_assert 'assert j["changed"] is False and j["revision"]==12 and j["reason"]=="owned-window-moved"'
touch "$root/backend/window-closed"
python - "$root/backend/workspaces.json" <<'PY'
import json,sys
path=sys.argv[1]; items=json.load(open(path))
for item in items:
    if item['name']=='synapse-child-b1-c6': item['windows']=1
open(path,'w').write(json.dumps(items))
PY
set +e
foreign=$($binary reconcile --format json)
foreign_rc=$?
set -e
[[ $foreign_rc == 4 ]]
printf '%s' "$foreign" | json_assert 'assert j["changed"] is False and j["revision"]==12 and j["reason"]=="foreign-occupancy"'
rm "$root/backend/window-closed"
python - "$root/backend/workspaces.json" "$root/backend/activewindow.json" <<'PY'
import json,sys
workspaces,window_path=sys.argv[1:]; items=json.load(open(workspaces)); window=json.load(open(window_path)); child=next(x for x in items if x['name']=='synapse-child-b1-c6')
for item in items:
    if item['name']=='1': item['windows']=0
window['workspace']={'id':child['id'],'name':child['name']}; window['fullscreen']=2; window['fullscreenClient']=2
open(workspaces,'w').write(json.dumps(items)); open(window_path,'w').write(json.dumps(window))
open(sys.argv[1].rsplit('/',1)[0]+'/current','w').write('synapse-child-b1-c6\n')
PY
occupied_exit=$($binary plan dedicated-fullscreen --format json)
occupied_exit_confirm="dedicated-fullscreen:exit:${occupied_ref}:b1-c6:r12"
$binary apply dedicated-fullscreen --window-ref "$occupied_ref" --revision 12 \
  --confirm "$occupied_exit_confirm" --format json \
  | json_assert 'assert j["applied"] is True and j["revision"]==13'

# Multiple dedicated sessions remain independently owned across and within bases.
multi_first_plan=$($binary plan dedicated-fullscreen --format json)
printf '%s' "$multi_first_plan" \
  | json_assert 'assert j["ready"] is True and j["operation"]=="enter" and j["childId"]=="b1-c7" and j["expectedRevision"]==13'
multi_first_ref=$(printf '%s' "$multi_first_plan" | python -c 'import json,sys; print(json.load(sys.stdin)["windowRef"])')
$binary apply dedicated-fullscreen --window-ref "$multi_first_ref" --revision 13 \
  --confirm "dedicated-fullscreen:enter:${multi_first_ref}:b1-c7:r13" --format json \
  | json_assert 'assert j["applied"] is True and j["revision"]==14'
cp "$root/backend/activewindow.json" "$root/backend/multi-first.json"
python - "$root/backend/workspaces.json" "$root/backend/current" \
  "$root/backend/activewindow.json" <<'PY'
import json,sys
workspaces,current,window_path=sys.argv[1:]
items=json.load(open(workspaces))
for item in items:
    if item['name']=='2': item['windows']=1
window={'address':'0xdef456','mapped':True,'hidden':False,'pinned':False,
        'workspace':{'id':2,'name':'2'},'pid':5252,'fullscreen':0,
        'fullscreenClient':0,'stableId':'stable-test-2'}
open(workspaces,'w').write(json.dumps(items)); open(current,'w').write('2\n')
open(window_path,'w').write(json.dumps(window))
PY
multi_second_plan=$($binary plan dedicated-fullscreen --format json)
printf '%s' "$multi_second_plan" \
  | json_assert 'assert j["ready"] is True and j["operation"]=="enter" and j["base"]==2 and j["childId"]=="b2-c8" and j["expectedRevision"]==14'
multi_second_ref=$(printf '%s' "$multi_second_plan" | python -c 'import json,sys; print(json.load(sys.stdin)["windowRef"])')
$binary apply dedicated-fullscreen --window-ref "$multi_second_ref" --revision 14 \
  --confirm "dedicated-fullscreen:enter:${multi_second_ref}:b2-c8:r14" --format json \
  | json_assert 'assert j["applied"] is True and j["revision"]==15'
cp "$root/backend/activewindow.json" "$root/backend/multi-second.json"
python - "$SYNAPSE_WORKSPACES_STATE" <<'PY'
import json,sys
state=json.load(open(sys.argv[1]))
assert state['schema']=='synapse.workspaces.state/v3'
assert [x['id'] for x in state['children'] if x['purpose']=='dedicated-fullscreen']==['b1-c7','b2-c8']
PY
$binary activate base:2 --format json >/dev/null
python - "$root/backend/workspaces.json" "$root/backend/activewindow.json" <<'PY'
import json,sys
workspaces,window_path=sys.argv[1:]
items=json.load(open(workspaces))
for item in items:
    if item['name']=='2': item['windows']=1
window={'address':'0x987654','mapped':True,'hidden':False,'pinned':False,
        'workspace':{'id':2,'name':'2'},'pid':6262,'fullscreen':0,
        'fullscreenClient':0,'stableId':'stable-test-3'}
open(workspaces,'w').write(json.dumps(items)); open(window_path,'w').write(json.dumps(window))
PY
multi_third_plan=$($binary plan dedicated-fullscreen --format json)
printf '%s' "$multi_third_plan" \
  | json_assert 'assert j["ready"] is True and j["operation"]=="enter" and j["base"]==2 and j["childId"]=="b2-c9" and j["expectedRevision"]==15'
multi_third_ref=$(printf '%s' "$multi_third_plan" | python -c 'import json,sys; print(json.load(sys.stdin)["windowRef"])')
$binary apply dedicated-fullscreen --window-ref "$multi_third_ref" --revision 15 \
  --confirm "dedicated-fullscreen:enter:${multi_third_ref}:b2-c9:r15" --format json \
  | json_assert 'assert j["applied"] is True and j["revision"]==16'
cp "$root/backend/activewindow.json" "$root/backend/multi-third.json"
$binary activate base:3 --format json >/dev/null
python - "$root/backend/workspaces.json" "$root/backend/activewindow.json" <<'PY'
import json,sys
workspaces,window_path=sys.argv[1:]
items=json.load(open(workspaces))
for item in items:
    if item['name']=='3': item['windows']=1
window={'address':'0xfedcba','mapped':True,'hidden':False,'pinned':False,
        'workspace':{'id':3,'name':'3'},'pid':7272,'fullscreen':0,
        'fullscreenClient':0,'stableId':'stable-test-4'}
open(workspaces,'w').write(json.dumps(items)); open(window_path,'w').write(json.dumps(window))
PY
multi_fourth_plan=$($binary plan dedicated-fullscreen --format json)
printf '%s' "$multi_fourth_plan" \
  | json_assert 'assert j["ready"] is True and j["operation"]=="enter" and j["base"]==3 and j["childId"]=="b3-c10" and j["expectedRevision"]==16'
multi_fourth_ref=$(printf '%s' "$multi_fourth_plan" | python -c 'import json,sys; print(json.load(sys.stdin)["windowRef"])')
$binary apply dedicated-fullscreen --window-ref "$multi_fourth_ref" --revision 16 \
  --confirm "dedicated-fullscreen:enter:${multi_fourth_ref}:b3-c10:r16" --format json \
  | json_assert 'assert j["applied"] is True and j["revision"]==17'
cp "$root/backend/activewindow.json" "$root/backend/multi-fourth.json"
python - "$root/backend/multi-first.json" "$root/backend/multi-second.json" \
  "$root/backend/multi-third.json" "$root/backend/multi-fourth.json" \
  "$root/backend/clients.json" <<'PY'
import json,sys
clients=[json.load(open(path)) for path in sys.argv[1:5]]
open(sys.argv[5],'w').write(json.dumps(clients))
PY
$binary status --format json | json_assert 'assert j["revision"]==17 and j["childCount"]==4 and j["dedicatedFullscreen"]=={"active":True,"count":4} and j["dedicatedFullscreens"]==[{"base":1,"childId":"b1-c7"},{"base":2,"childId":"b2-c8"},{"base":2,"childId":"b2-c9"},{"base":3,"childId":"b3-c10"}] and j["current"]=={"kind":"child","base":3,"childId":"b3-c10"}'
$binary reconcile --format json \
  | json_assert 'assert j["changed"] is False and j["revision"]==17 and j["sessionCount"]==4 and j["cleanedCount"]==0 and j["reason"]=="session-active"'
python - "$root/backend/multi-third.json" "$root/backend/multi-fourth.json" \
  "$root/backend/clients.json" "$root/backend/workspaces.json" <<'PY'
import json,sys
third,fourth,clients_path,workspaces=sys.argv[1:]
moved=json.load(open(third)); moved['workspace']={'id':4,'name':'4'}; moved['fullscreen']=0; moved['fullscreenClient']=0
open(clients_path,'w').write(json.dumps([moved,json.load(open(fourth))]))
items=json.load(open(workspaces))
for item in items:
    if item['name'] in ('synapse-child-b1-c7','synapse-child-b2-c8','synapse-child-b2-c9'):
        item['windows']=0
    if item['name']=='4': item['windows']=1
open(workspaces,'w').write(json.dumps(items))
PY
multi_cleanup=$($binary reconcile --format json)
printf '%s' "$multi_cleanup" | json_assert 'assert j["changed"] is True and j["revision"]==18 and j["sessionCount"]==4 and j["cleanedCount"]==2 and j["reason"]=="window-closed" and "childId" not in j and not any(k in j for k in ("windowRef","address","pid","title","class","appId"))'
python - "$SYNAPSE_WORKSPACES_STATE" <<'PY'
import json,sys
state=json.load(open(sys.argv[1]))
assert state['schema']=='synapse.workspaces.state/v3' and state['revision']==18
assert [x['id'] for x in state['children']]==['b2-c9','b3-c10']
PY
python - "$root/backend/multi-fourth.json" "$root/backend/clients.json" \
  "$root/backend/workspaces.json" <<'PY'
import json,sys
fourth,clients_path,workspaces=sys.argv[1:]
open(clients_path,'w').write(json.dumps([json.load(open(fourth))]))
items=json.load(open(workspaces))
for item in items:
    if item['name'] in ('synapse-child-b2-c9','4'): item['windows']=0
open(workspaces,'w').write(json.dumps(items))
PY
moved_cleanup=$($binary reconcile --format json)
printf '%s' "$moved_cleanup" | json_assert 'assert j["changed"] is True and j["revision"]==19 and j["sessionCount"]==2 and j["cleanedCount"]==1 and j["childId"]=="b2-c9" and j["reason"]=="window-closed"'
python - "$SYNAPSE_WORKSPACES_STATE" <<'PY'
import json,sys
state=json.load(open(sys.argv[1]))
assert state['schema']=='synapse.workspaces.state/v2' and state['revision']==19
assert [x['id'] for x in state['children']]==['b3-c10']
PY
multi_exit_plan=$($binary plan dedicated-fullscreen --format json)
printf '%s' "$multi_exit_plan" \
  | json_assert 'assert j["ready"] is True and j["operation"]=="exit" and j["childId"]=="b3-c10" and j["expectedRevision"]==19'
$binary apply dedicated-fullscreen --window-ref "$multi_fourth_ref" --revision 19 \
  --confirm "dedicated-fullscreen:exit:${multi_fourth_ref}:b3-c10:r19" --format json \
  | json_assert 'assert j["applied"] is True and j["revision"]==20'
rm "$root/backend/clients.json"
$binary status --format json \
  | json_assert 'assert j["revision"]==20 and j["childCount"]==0 and j["dedicatedFullscreen"]=={"active":False} and j["dedicatedFullscreens"]==[] and j["current"]=={"kind":"base","base":3}'
python - "$SYNAPSE_WORKSPACES_STATE" <<'PY'
import json,sys
state=json.load(open(sys.argv[1])); assert state['schema']=='synapse.workspaces.state/v1'
PY
expect_exit 2 "$binary" status --once
expect_exit 2 "$binary" reconcile --once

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
python - "$SYNAPSE_WORKSPACES_STATE" <<'PY'
import json,sys
path=sys.argv[1]; value=json.load(open(path)); value['schema']='synapse.workspaces.state/v2'
value['children']=[{'id':'b1-c4','workspace':'synapse-child-b1-c4','base':1,'ordinal':4,'lifetime':'ephemeral','purpose':'dedicated-fullscreen','windowRef':'bad'}]
value['nextOrdinal']=5
open(path,'w').write(json.dumps(value))
PY
expect_fail "$binary" status --format json
python - "$SYNAPSE_WORKSPACES_STATE" <<'PY'
import json,sys
path=sys.argv[1]; value=json.load(open(path)); value['schema']='synapse.workspaces.state/v2'
value['children']=[
 {'id':'b1-c4','workspace':'synapse-child-b1-c4','base':1,'ordinal':4,'lifetime':'ephemeral','purpose':'dedicated-fullscreen','windowRef':'w-0000000000000001'},
 {'id':'b2-c5','workspace':'synapse-child-b2-c5','base':2,'ordinal':5,'lifetime':'ephemeral','purpose':'dedicated-fullscreen','windowRef':'w-0000000000000002'}]
value['nextOrdinal']=6
open(path,'w').write(json.dumps(value))
PY
expect_fail "$binary" status --format json
python - "$SYNAPSE_WORKSPACES_STATE" <<'PY'
import json,sys
path=sys.argv[1]; value=json.load(open(path)); value['schema']='synapse.workspaces.state/v3'
value['children']=[
 {'id':'b1-c4','workspace':'synapse-child-b1-c4','base':1,'ordinal':4,'lifetime':'ephemeral','purpose':'dedicated-fullscreen','windowRef':'w-0000000000000001'},
 {'id':'b2-c5','workspace':'synapse-child-b2-c5','base':2,'ordinal':5,'lifetime':'ephemeral','purpose':'dedicated-fullscreen','windowRef':'w-0000000000000001'}]
value['nextOrdinal']=6
open(path,'w').write(json.dumps(value))
PY
expect_fail "$binary" status --format json
cp "$root/state/good.json" "$SYNAPSE_WORKSPACES_STATE"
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

# Production native-Lua Hyprland uses typed dispatcher expressions. Reset the
# fixture and prove auto-detection plus a complete dedicated enter/exit cycle.
rm -f "$SYNAPSE_WORKSPACES_STATE" "$SYNAPSE_WORKSPACES_CONFIG" \
  "$root/backend/clients.json" "$root/backend/window-closed" \
  "$root/backend/fail-fullscreen"
cat >"$root/backend/workspaces.json" <<'JSON'
[{"id":1,"name":"1","windows":1},{"id":2,"name":"2","windows":0},{"id":3,"name":"3","windows":0},{"id":4,"name":"4","windows":0}]
JSON
printf '1\n' >"$root/backend/current"
cat >"$root/backend/activewindow.json" <<'JSON'
{"address":"0xabc123","mapped":true,"hidden":false,"pinned":false,"workspace":{"id":1,"name":"1"},"pid":4242,"fullscreen":0,"fullscreenClient":0,"stableId":"stable-test-1"}
JSON
: >"$root/backend/calls"
: >"$root/backend/native-lua"
$binary apply ensure-bases --revision 0 --confirm ensure-bases:r0 --format json \
  | json_assert 'assert j["applied"] is True and j["revision"]==1'
lua_plan=$($binary plan dedicated-fullscreen --format json)
lua_ref=$(printf '%s' "$lua_plan" | python -c 'import json,sys; print(json.load(sys.stdin)["windowRef"])')
printf '%s' "$lua_plan" \
  | json_assert 'assert j["ready"] is True and j["operation"]=="enter" and j["childId"]=="b1-c1" and j["expectedRevision"]==1'
$binary apply dedicated-fullscreen --window-ref "$lua_ref" --revision 1 \
  --confirm "dedicated-fullscreen:enter:${lua_ref}:b1-c1:r1" --format json \
  | json_assert 'assert j["applied"] is True and j["revision"]==2 and j["operation"]=="enter"'
[[ $(cat "$root/backend/current") == synapse-child-b1-c1 ]]
grep -Fq 'lua hl.dsp.window.move({ workspace = "name:synapse-child-b1-c1", follow = false, window = "address:0xabc123" })' "$root/backend/calls"
grep -Fq 'lua hl.dsp.focus({ workspace = "name:synapse-child-b1-c1" })' "$root/backend/calls"
grep -Fq 'lua hl.dsp.window.fullscreen({ mode = "fullscreen", action = "set", window = "address:0xabc123" })' "$root/backend/calls"
lua_exit=$($binary plan dedicated-fullscreen --format json)
printf '%s' "$lua_exit" \
  | json_assert 'assert j["ready"] is True and j["operation"]=="exit" and j["expectedRevision"]==2'
$binary apply dedicated-fullscreen --window-ref "$lua_ref" --revision 2 \
  --confirm "dedicated-fullscreen:exit:${lua_ref}:b1-c1:r2" --format json \
  | json_assert 'assert j["applied"] is True and j["revision"]==3 and j["operation"]=="exit"'
[[ $(cat "$root/backend/current") == 1 ]]
grep -Fq 'lua hl.dsp.window.fullscreen({ mode = "fullscreen", action = "unset", window = "address:0xabc123" })' "$root/backend/calls"
grep -Fq 'lua hl.dsp.window.move({ workspace = "1", follow = false, window = "address:0xabc123" })' "$root/backend/calls"
grep -Fq 'lua hl.dsp.focus({ workspace = "1" })' "$root/backend/calls"
! grep -Eq '^(move|focus|fullscreen) ' "$root/backend/calls"

# Exit status zero is insufficient: a native dispatcher mutation must acknowledge exact ok.
reject_plan=$($binary plan dedicated-fullscreen --format json)
reject_ref=$(printf '%s' "$reject_plan" | python -c 'import json,sys; print(json.load(sys.stdin)["windowRef"])')
touch "$root/backend/native-reject-move"
set +e
reject_result=$($binary apply dedicated-fullscreen --window-ref "$reject_ref" --revision 3 \
  --confirm "dedicated-fullscreen:enter:${reject_ref}:b1-c2:r3" --format json)
reject_status=$?
set -e
[[ $reject_status == 1 ]]
printf '%s' "$reject_result" \
  | json_assert 'assert j["applied"] is False and j["revision"]==3 and j["reasonId"]=="synapse.workspaces.error.move-window"'
rm "$root/backend/native-reject-move"
$binary status --format json \
  | json_assert 'assert j["revision"]==3 and j["childCount"]==0 and j["current"]=={"kind":"base","base":1}'

SYNAPSE_WORKSPACES_HYPR_DISPATCH=invalid expect_exit 3 \
  "$binary" activate base:1 --format json
rm "$root/backend/native-lua"

echo 'synapse-workspaces tests: PASS'
