#!/usr/bin/env bash
# Pull the numbers out of a live_run.sh transcript: for player 1 (session 1, the one the MCP calls act
# on) the server's own arms, toolHold and motion fields per response, with min/max/changes.
# Usage: live_summarize.sh live_out.txt
f=${1:?transcript}
unesc() { sed 's/\\\\\\"/"/g; s/\\"/"/g'; }
first() { grep -o "$1" | head -1; }
: > /tmp/hwv/arm_samples.txt; : > /tmp/hwv/motion_samples.txt; : > /tmp/hwv/hold_samples.txt
grep '^  -> ' "$f" | unesc | while IFS= read -r line; do
  echo "$line" | first '"arms":{"left":{"shoulder":[-0-9.]*,"elbow":[-0-9.]*,[^}]*},"right":{"shoulder":[-0-9.]*,"elbow":[-0-9.]*' |
    sed 's/"arms":{"left":{"shoulder":\([-0-9.]*\),"elbow":\([-0-9.]*\),.*"right":{"shoulder":\([-0-9.]*\),"elbow":\([-0-9.]*\)/\1 \2 \3 \4/' >> /tmp/hwv/arm_samples.txt
  echo "$line" | first '"motion":{[^}]*}' |
    sed 's/.*"rawSnapshots":\([0-9]*\),"rawMaxStep":\([0-9.]*\),"rawMaxSpeed":\([0-9.]*\),"rawJumps":\([0-9]*\),"sentUpdates":\([0-9]*\),"sentMaxStep":\([0-9.]*\),"sentMaxSpeed":\([0-9.]*\),"sentJumps":\([0-9]*\),"sentMaxVelErr":\([0-9.]*\).*/\1 \2 \3 \4 \5 \6 \7 \8 \9/' >> /tmp/hwv/motion_samples.txt
  echo "$line" | first '"toolHold":{[^}]*}' >> /tmp/hwv/hold_samples.txt
done
echo "player 1 arm samples: $(wc -l < /tmp/hwv/arm_samples.txt)  (columns: left shoulder, left elbow, right shoulder, right elbow, radians)"
awk '{for(i=1;i<=4;i++){if(NR==1||$i<mn[i])mn[i]=$i;if(NR==1||$i>mx[i])mx[i]=$i;if(NR>1&&$i!=pv[i])ch[i]++;pv[i]=$i}} END{n[1]="left_shoulder";n[2]="left_elbow";n[3]="right_shoulder";n[4]="right_elbow";for(i=1;i<=4;i++)printf "%s min=%s max=%s changes_between_samples=%d\n",n[i],mn[i],mx[i],ch[i]}' /tmp/hwv/arm_samples.txt
echo "--- player 1 toolHold states seen (count, state)"
sort /tmp/hwv/hold_samples.txt | uniq -c
echo "--- player 1 motion counters over the session (rawSnapshots rawMaxStep rawMaxSpeed rawJumps sentUpdates sentMaxStep sentMaxSpeed sentJumps sentMaxVelErr)"
n=$(wc -l < /tmp/hwv/motion_samples.txt)
for i in 1 $((n/4)) $((n/2)) $((3*n/4)) $n; do sed -n "${i}p" /tmp/hwv/motion_samples.txt; done
echo "--- sentMaxStep first and last, and the sample where it last grew"
awk 'NR==1{f=$6} {if($6>m){m=$6;at=NR}} END{printf "first=%s last=%s max=%s last_grew_at_sample=%d of %d\n",f,$6,m,at,NR}' /tmp/hwv/motion_samples.txt
