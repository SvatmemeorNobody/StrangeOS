#!/bin/zsh
#
# bundle.zsh — recursively bundle every file under a directory into one file.
#
# Usage:
#   bundle.zsh <folder_path> <output_file> [-e "dir1,dir2"]...
#
#   -e, --exclude LIST   Comma separated names/paths to skip. May be repeated.
#                        * bare name      -> matches at any depth  (node_modules)
#                        * relative path  -> matches from the root (src/generated)
#                        * absolute path inside <folder_path> is accepted too.
#                        Excluded directories are *pruned* — they are never walked.

emulate -L zsh
setopt extended_glob no_aliases

typeset -r PROG=${0:t}

usage() {
  print -ru2 -- "Usage: $PROG <folder_path> <output_file> [-e \"dir1,dir2\"]..."
  print -ru2 -- ""
  print -ru2 -- "  -e, --exclude LIST  Comma separated names/paths to skip (repeatable)."
  print -ru2 -- "                      Bare names match at any depth (e.g. node_modules)."
  print -ru2 -- "                      Paths are relative to <folder_path> (e.g. src/gen)."
  print -ru2 -- "                      Excluded directories are pruned, not walked."
}

# ------------------------------------------------------------------ args ---
typeset target_dir='' output_file=''
typeset -a raw_excludes=()

while (( $# )); do
  case $1 in
    -e|--exclude)
      shift
      (( $# )) || { print -ru2 -- "$PROG: -e needs an argument"; usage; exit 1 }
      raw_excludes+=("${(@s:,:)1}")
      ;;
    -h|--help) usage; exit 0 ;;
    --) shift; break ;;
    -*) print -ru2 -- "$PROG: unknown option: $1"; usage; exit 1 ;;
    *)
      if   [[ -z $target_dir  ]]; then target_dir=$1
      elif [[ -z $output_file ]]; then output_file=$1
      else print -ru2 -- "$PROG: unexpected argument: $1"; usage; exit 1
      fi
      ;;
  esac
  shift
done

# anything left after `--`
while (( $# )); do
  if   [[ -z $target_dir  ]]; then target_dir=$1
  elif [[ -z $output_file ]]; then output_file=$1
  else print -ru2 -- "$PROG: unexpected argument: $1"; usage; exit 1
  fi
  shift
done

[[ -n $target_dir && -n $output_file ]] || { usage; exit 1 }

# --------------------------------------------------------- normalisation ---
target_dir=${target_dir:A}
[[ -d $target_dir ]] || { print -ru2 -- "$PROG: not a directory: $target_dir"; exit 1 }

output_file=${output_file:A}
[[ -d ${output_file:h} ]] || {
  print -ru2 -- "$PROG: no such directory: ${output_file:h}"
  exit 1
}

typeset -a excludes=()
typeset raw
for raw in "${raw_excludes[@]}"; do
  raw=${raw##[[:space:]]#}      # ltrim
  raw=${raw%%[[:space:]]#}      # rtrim
  raw=${raw%%/##}               # drop trailing slashes
  [[ -z $raw ]] && continue

  if [[ $raw == /* ]]; then
    # absolute path -> must live inside target_dir, store it relative
    raw=${raw:A}
    if [[ $raw == $target_dir ]]; then
      print -ru2 -- "$PROG: ignoring exclusion of the target directory itself"
      continue
    fi
    if [[ $raw != $target_dir/* ]]; then
      print -ru2 -- "$PROG: ignoring exclusion outside target: $raw"
      continue
    fi
    raw=${raw#$target_dir/}
  else
    raw=${raw#./}
    [[ -z $raw ]] && continue
  fi

  excludes+=("$raw")
done
excludes=("${(@u)excludes}")      # dedupe

# -------------------------------------------------------------- walking ---
typeset g_target=$target_dir
typeset g_output=$output_file
typeset -a g_excludes=("${excludes[@]}")
integer g_count=0
integer g_out_fd=0

# is_excluded <path-relative-to-target>
is_excluded() {
  local rel=$1 exc
  for exc in "${g_excludes[@]}"; do
    if [[ $exc == */* ]]; then
      # a path-relative exclusion: match exactly or anything underneath it
      [[ $rel == "$exc" || $rel == "$exc"/* ]] && return 0
    else
      # a bare name: match any path component
      [[ $rel == "$exc"      || $rel == */"$exc" ||
         $rel == "$exc"/*    || $rel == */"$exc"/* ]] && return 0
    fi
  done
  return 1
}

emit() {
  local f=$1
  print -r -- "path: $f"    >&$g_out_fd
  print -r -- "content:"    >&$g_out_fd
  cat -- "$f"               >&$g_out_fd
  # keep the delimiter on its own line even if the file has no trailing \n
  if [[ -n $(tail -c 1 -- "$f" 2>/dev/null) ]]; then
    print -r -- ""          >&$g_out_fd
  fi
  print -r -- "|||"         >&$g_out_fd
  (( g_count += 1 ))
}

walk() {
  local dir=$1 entry rel
  local -a entries

  { entries=("$dir"/*(DN)) } 2>/dev/null   # D = dotfiles, N = null if no match

  for entry in "${entries[@]}"; do
    [[ -L $entry ]] && continue            # never follow symlinks (matches old (.) behaviour)
    [[ $entry == "$g_output" ]] && continue
    rel=${entry#$g_target/}
    is_excluded "$rel" && continue         # <-- prunes the whole subtree
    if [[ -d $entry ]]; then
      walk "$entry"
    elif [[ -f $entry ]]; then
      emit "$entry"
    fi
  done
}

# ---------------------------------------------------------------- run it ---
if (( ${#excludes} )); then
  print -r -- "Excluding: ${(j:, :)excludes}"
fi

exec {g_out_fd}> "$output_file" || {
  print -ru2 -- "$PROG: cannot write $output_file"
  exit 1
}

walk "$g_target"

exec {g_out_fd}>&-

print -r -- "Successfully bundled '$g_target' into '$g_output' ($g_count files)."
