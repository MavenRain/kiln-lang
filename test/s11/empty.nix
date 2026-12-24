# kiln-export-v1 nix
# lost: refusal of undeclared writes
# lost: early cutoff by content
# lost: at most k actions
# lost: program name in argv[0]
# lost: digest check of the tool
# lost: time limit
# lost: limits of the two streams
# lost: recovery from the journal
# note: if the Nix sandbox is off, an action can read undeclared files
let
  input = path: builtins.path { inherit path; name = "kiln-input"; };
in
{ all = [ ]; }
