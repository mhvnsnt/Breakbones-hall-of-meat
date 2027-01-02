# every engine commit since $REGISTER_BASE has its entry; needs the history, which git archive does not have
# REGISTER_TOOL: the check, for a branch older than it. REGISTER_KNOWN: commits accepted without an entry.
R=$REPO; H=$WORK/history
[ -f $SRC/tools/engine_register.py ] || [ -n "$REGISTER_TOOL" ] || { git -C $R merge-base --is-ancestor $COMMIT $REGISTER_BASE && echo "older than the register" && exit 0; }
rm -rf $H; git clone -q -s -n $R $H; git -C $H -c core.autocrlf=false checkout -q --detach $COMMIT
[ -f $H/tools/engine_register.py ] || cp "$REGISTER_TOOL" $H/tools/engine_register.py
python3 $H/tools/engine_register.py --check $REGISTER_BASE > $WORK/register.txt 2>&1 && { cat $WORK/register.txt; exit 0; }
cat $WORK/register.txt; [ -n "$REGISTER_KNOWN" ] || exit 1
left=$(grep -v "^engine register:" $WORK/register.txt | grep -vE "$(echo $REGISTER_KNOWN | tr ' ' '|')" | grep -v '^ *$')
[ -z "$left" ] || { echo "not accepted: $left"; exit 1; }
echo "accepted without an entry: $REGISTER_KNOWN"
