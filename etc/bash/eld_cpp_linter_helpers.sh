#!/usr/bin/env bash

# Helpers for checking/fixing cpp-linter style issues on PR-changed files.
# Usage:
#   source etc/bash/eld_cpp_linter_helpers.sh
#   eld_cpp_linter_checks --help
#   eld_cpp_linter_check --help
#   eld_cpp_linter_check_conventions --help
#   eld_cpp_linter_fix --help

eld_cpp_linter_usage() {
  cat <<'EOF'
Usage:
  eld_cpp_linter_checks [--base-branch <branch> | --diff-range <revision>] [--build-directory <path>] [--annotations] [tool options]
  eld_cpp_linter_check [--base-branch <branch> | --diff-range <revision>] [--build-directory <path>] [--file <path>] [tool options]
  eld_cpp_linter_check_conventions [--diff-range <revision>] [--build-directory <path>] [--annotations] [--require-custom-checks] [tool options]
  eld_cpp_linter_fix [--base-branch <branch>] [--build-directory <path>] [--file <path>]

Tool options for checks:
  --clang-tidy <executable>  Override clang-tidy on PATH.
  --target <triple>          Pass --target to clang-tidy's compiler driver.

Behavior:
  - --base-branch defaults to $BASE_BRANCH, or "main" if unset.
  - --build-directory is optional and should contain compile_commands.json.
  - --file limits check/fix to one explicit file.
  - General check/fix operates on files changed in: origin/<base-branch>...HEAD
  - --diff-range overrides that default for checks without fetching.
  - Targets C/C++ sources: .c .cc .cpp .cxx .h .hh .hpp .hxx .inc .def
  - This helper only runs clang-tidy checks/fixes (not clang-format checks).

Combined checks:
  - By default, checks committed PR changes in origin/<base-branch>...HEAD.
  - Use --diff-range HEAD to check staged and unstaged changes instead.
  - Runs the general clang-tidy check and the changed-line convention check.
  - Runs both even if one fails, and returns nonzero if either fails.

Convention check:
  - Requires Python 3, a compilation database, and clang-tidy on PATH.
  - Runs only built-in checks when custom checks are unavailable, unless
    --require-custom-checks is set (as in CI).
  - Checks added lines in internal ELD sources without applying fixes.
  - --diff-range defaults to origin/${BASE_BRANCH:-main}...HEAD, without fetching.
  - Use --diff-range HEAD to check staged and unstaged changes to tracked files.
  - --annotations emits GitHub Actions warnings.
EOF
}

_eld_cpp_linter_changed_files() {
  local base_branch="$1"
  local diff_range="${2:-}"
  if [[ -z "$diff_range" ]]; then
    git fetch origin "$base_branch" >/dev/null 2>&1 || true
    diff_range="origin/${base_branch}...HEAD"
  fi
  local changed_files file_path
  changed_files="$(git diff --name-only --diff-filter=ACMRT "$diff_range" --)" || return 1
  while IFS= read -r file_path; do
    if _eld_cpp_linter_is_cpp_file "$file_path"; then
      printf '%s\n' "$file_path"
    fi
  done <<< "$changed_files"
}

_eld_cpp_linter_compile_db_dir() {
  local root="$1"
  local requested="${2:-}"
  if [[ -n "$requested" ]]; then
    if [[ -f "$requested/compile_commands.json" ]]; then
      echo "$requested"
      return 0
    fi
    if [[ -f "$root/$requested/compile_commands.json" ]]; then
      echo "$root/$requested"
      return 0
    fi
    return 1
  fi
  local d
  for d in "." "build" "llvm-build-ext-clang-debug" "../../../llvm-build-release"; do
    if [[ -f "$root/$d/compile_commands.json" ]]; then
      echo "$root/$d"
      return 0
    fi
  done
  return 1
}

_eld_cpp_linter_is_cpp_file() {
  local f="$1"
  [[ "$f" =~ \.(c|cc|cpp|cxx|h|hh|hpp|hxx|inc|def)$ ]]
}

_eld_cpp_linter_print_failure_details() {
  local tidy_out="$1"
  echo "    clang-tidy diagnostics:"
  sed 's/^/      /' "$tidy_out"
}

eld_cpp_linter_check_conventions() (
  local diff_range="origin/${BASE_BRANCH:-main}...HEAD"
  local requested_build_dir=""
  local -a runner_args=()
  while [[ $# -gt 0 ]]; do
    case "$1" in
      -h|--help)
        eld_cpp_linter_usage
        return 0
        ;;
      --diff-range)
        [[ $# -ge 2 && -n "$2" ]] || { echo "Missing value for --diff-range" >&2; return 1; }
        diff_range="$2"
        shift 2
        ;;
      --build-directory)
        [[ $# -ge 2 && -n "$2" ]] || { echo "Missing value for --build-directory" >&2; return 1; }
        requested_build_dir="$2"
        shift 2
        ;;
      --annotations|--require-custom-checks)
        runner_args+=("$1")
        shift
        ;;
      --clang-tidy|--target)
        [[ $# -ge 2 && -n "$2" ]] || { echo "Missing value for $1" >&2; return 1; }
        runner_args+=("$1" "$2")
        shift 2
        ;;
      *)
        echo "Unknown argument: $1" >&2
        eld_cpp_linter_usage >&2
        return 1
        ;;
    esac
  done

  local root compile_db_dir
  root="$(git rev-parse --show-toplevel)" || return 1
  if ! compile_db_dir="$(_eld_cpp_linter_compile_db_dir "$root" "$requested_build_dir")"; then
    echo "No compile_commands.json found; pass --build-directory with a configured build." >&2
    return 1
  fi
  compile_db_dir="$(cd "$compile_db_dir" && pwd)" || return 1
  cd "$root" || return 1
  python3 .github/workflows/scripts/check_eld_conventions.py \
    "$diff_range" "$compile_db_dir" "${runner_args[@]}"
)

eld_cpp_linter_checks() (
  local base_branch="${BASE_BRANCH:-main}"
  local diff_range=""
  local -a build_args=() annotation_args=() general_args=() tool_args=()
  while [[ $# -gt 0 ]]; do
    case "$1" in
      -h|--help)
        eld_cpp_linter_usage
        return 0
        ;;
      --base-branch|--diff-range|--build-directory|--clang-tidy|--target)
        [[ $# -ge 2 && -n "$2" ]] || { echo "Missing value for $1" >&2; return 1; }
        case "$1" in
          --base-branch) base_branch="$2" ;;
          --diff-range) diff_range="$2" ;;
          --build-directory) build_args=("$1" "$2") ;;
          --clang-tidy|--target) tool_args+=("$1" "$2") ;;
        esac
        shift 2
        ;;
      --annotations)
        annotation_args=("$1")
        shift
        ;;
      *)
        echo "Unknown argument: $1" >&2
        eld_cpp_linter_usage >&2
        return 1
        ;;
    esac
  done

  if [[ -z "$diff_range" ]]; then
    general_args=(--base-branch "$base_branch")
    diff_range="origin/${base_branch}...HEAD"
  else
    general_args=(--diff-range "$diff_range")
  fi

  local failed=0
  printf 'Checking git diff %s\n' "$diff_range"
  echo "Running general clang-tidy checks:"
  (eld_cpp_linter_check "${general_args[@]}" "${build_args[@]}" "${tool_args[@]}") || failed=1
  echo "Running ELD convention checks:"
  eld_cpp_linter_check_conventions --diff-range "$diff_range" \
    "${build_args[@]}" "${annotation_args[@]}" "${tool_args[@]}" || failed=1
  return "$failed"
)

eld_cpp_linter_check() {
  local base_branch="${BASE_BRANCH:-main}"
  local diff_range=""
  local requested_build_dir=""
  local requested_file=""
  local requested_tidy=""
  local -a target_args=()
  while [[ $# -gt 0 ]]; do
    case "$1" in
      --clang-tidy|--target)
        [[ $# -ge 2 && -n "$2" ]] || { echo "Missing value for $1" >&2; return 1; }
        case "$1" in
          --clang-tidy) requested_tidy="$2" ;;
          --target) target_args=("--extra-arg=--target=$2") ;;
        esac
        shift 2
        ;;
      -h|--help)
        eld_cpp_linter_usage
        return 0
        ;;
      --base-branch)
        [[ $# -ge 2 ]] || { echo "Missing value for --base-branch"; return 1; }
        base_branch="$2"
        shift 2
        ;;
      --diff-range)
        [[ $# -ge 2 && -n "$2" ]] || { echo "Missing value for --diff-range" >&2; return 1; }
        diff_range="$2"
        shift 2
        ;;
      --build-directory)
        [[ $# -ge 2 ]] || { echo "Missing value for --build-directory"; return 1; }
        requested_build_dir="$2"
        shift 2
        ;;
      --file)
        [[ $# -ge 2 ]] || { echo "Missing value for --file"; return 1; }
        requested_file="$2"
        shift 2
        ;;
      *)
        echo "Unknown argument: $1"
        eld_cpp_linter_usage
        return 1
        ;;
    esac
  done
  local green=$'\033[0;32m'
  local red=$'\033[0;31m'
  local yellow=$'\033[0;33m'
  local reset=$'\033[0m'
  local failed=0
  local root
  local file_path
  local -a files=()
  root="$(git rev-parse --show-toplevel)" || return 1
  cd "$root" || return 1

  if [[ -n "$requested_file" ]]; then
    file_path="$requested_file"
    if [[ ! -f "$file_path" && -f "$root/$file_path" ]]; then
      file_path="$root/$file_path"
    fi
    if [[ ! -f "$file_path" ]]; then
      echo "Requested file not found: $requested_file"
      return 1
    fi
    if ! _eld_cpp_linter_is_cpp_file "$file_path"; then
      echo "Requested file is not a supported C/C++ source/header: $requested_file"
      return 1
    fi
    files=("$file_path")
  else
    local changed_files
    changed_files="$(_eld_cpp_linter_changed_files "$base_branch" "$diff_range")" || return 1
    if [[ -n "$changed_files" ]]; then
      mapfile -t files <<< "$changed_files"
    fi
  fi
  if [[ ${#files[@]} -eq 0 ]]; then
    echo "No changed C/C++ files to lint."
    return 0
  fi

  echo "Checking ${#files[@]} changed C/C++ file(s):"
  local f
  for f in "${files[@]}"; do
    echo "  - $f"
  done

  local tidy_bin=""
  if ! tidy_bin="$(type -P -- "${requested_tidy:-clang-tidy}")" && [[ -n "$requested_tidy" ]]; then
    printf 'clang-tidy executable not found: %s\n' "$requested_tidy" >&2
    return 1
  fi

  local compile_db_dir=""
  if ! compile_db_dir="$(_eld_cpp_linter_compile_db_dir "$root" "$requested_build_dir")"; then
    if [[ -n "$requested_build_dir" ]]; then
      printf "%b[FAILED]%b build-dir does not contain compile_commands.json: %s\n" "$red" "$reset" "$requested_build_dir"
      return 1
    fi
    compile_db_dir=""
  fi
  if [[ -z "$tidy_bin" || -z "$compile_db_dir" ]]; then
    printf "%b[INFO]%b clang-tidy check skipped (missing clang-tidy or compile_commands.json).\n" "$yellow" "$reset"
  fi

  local tidy_out tidy_rc
  for f in "${files[@]}"; do
    [[ -f "$f" ]] || continue

    if [[ -n "$tidy_bin" && -n "$compile_db_dir" ]]; then
      tidy_out="$(mktemp)"
      tidy_rc=0
      "$tidy_bin" "${target_args[@]}" -p "$compile_db_dir" "$f" >"$tidy_out" 2>&1 || tidy_rc=$?
      if grep -Eq '^Skipping .*\. Compile command not found\.$' "$tidy_out"; then
        printf "%b[SKIPPED]%b clang-tidy  %s\n" "$yellow" "$reset" "$f"
      elif grep -Eq '(^|[^A-Za-z])warning:|(^|[^A-Za-z])error:' "$tidy_out"; then
        printf "%b[FAILED]%b clang-tidy  %s\n" "$red" "$reset" "$f"
        _eld_cpp_linter_print_failure_details "$tidy_out"
        failed=1
      elif [[ $tidy_rc -ne 0 ]]; then
        printf "%b[FAILED]%b clang-tidy  %s (exit %d)\n" "$red" "$reset" "$f" "$tidy_rc"
        _eld_cpp_linter_print_failure_details "$tidy_out"
        failed=1
      else
        printf "%b[PASSED]%b clang-tidy  %s\n" "$green" "$reset" "$f"
      fi
      rm -f "$tidy_out"
    fi
  done

  if [[ $failed -eq 0 ]]; then
    printf "%bcpp-linter check PASSED%b\n" "$green" "$reset"
  else
    printf "%bcpp-linter check FAILED%b\n" "$red" "$reset"
  fi
  return "$failed"
}

eld_cpp_linter_fix() {
  local base_branch="${BASE_BRANCH:-main}"
  local requested_build_dir=""
  local requested_file=""
  while [[ $# -gt 0 ]]; do
    case "$1" in
      -h|--help)
        eld_cpp_linter_usage
        return 0
        ;;
      --base-branch)
        [[ $# -ge 2 ]] || { echo "Missing value for --base-branch"; return 1; }
        base_branch="$2"
        shift 2
        ;;
      --build-directory)
        [[ $# -ge 2 ]] || { echo "Missing value for --build-directory"; return 1; }
        requested_build_dir="$2"
        shift 2
        ;;
      --file)
        [[ $# -ge 2 ]] || { echo "Missing value for --file"; return 1; }
        requested_file="$2"
        shift 2
        ;;
      *)
        echo "Unknown argument: $1"
        eld_cpp_linter_usage
        return 1
        ;;
    esac
  done
  local green=$'\033[0;32m'
  local red=$'\033[0;31m'
  local yellow=$'\033[0;33m'
  local reset=$'\033[0m'
  local failed=0
  local root
  local file_path
  root="$(git rev-parse --show-toplevel)" || return 1
  cd "$root" || return 1

  if [[ -n "$requested_file" ]]; then
    file_path="$requested_file"
    if [[ ! -f "$file_path" && -f "$root/$file_path" ]]; then
      file_path="$root/$file_path"
    fi
    if [[ ! -f "$file_path" ]]; then
      echo "Requested file not found: $requested_file"
      return 1
    fi
    if ! _eld_cpp_linter_is_cpp_file "$file_path"; then
      echo "Requested file is not a supported C/C++ source/header: $requested_file"
      return 1
    fi
    files=("$file_path")
  else
    mapfile -t files < <(_eld_cpp_linter_changed_files "$base_branch")
  fi
  if [[ ${#files[@]} -eq 0 ]]; then
    echo "No changed C/C++ files to fix."
    return 0
  fi

  echo "Fixing ${#files[@]} changed C/C++ file(s):"
  local f
  for f in "${files[@]}"; do
    echo "  - $f"
  done

  local tidy_bin=""
  command -v clang-tidy >/dev/null 2>&1 && tidy_bin="clang-tidy"

  local compile_db_dir=""
  if ! compile_db_dir="$(_eld_cpp_linter_compile_db_dir "$root" "$requested_build_dir")"; then
    if [[ -n "$requested_build_dir" ]]; then
      printf "%b[FAILED]%b build-dir does not contain compile_commands.json: %s\n" "$red" "$reset" "$requested_build_dir"
      return 1
    fi
    compile_db_dir=""
  fi

  if [[ -z "$tidy_bin" || -z "$compile_db_dir" ]]; then
    printf "%b[INFO]%b clang-tidy -fix skipped (missing clang-tidy or compile_commands.json).\n" "$yellow" "$reset"
  else
    local tidy_out tidy_rc
    for f in "${files[@]}"; do
      [[ -f "$f" ]] || continue
      tidy_out="$(mktemp)"
      tidy_rc=0
      "$tidy_bin" -p "$compile_db_dir" -fix -fix-errors "$f" >"$tidy_out" 2>&1 ||
          tidy_rc=$?
      if grep -Eq '^Skipping .*\. Compile command not found\.$' "$tidy_out"; then
        printf "%b[SKIPPED]%b   clang-tidy  %s\n" "$yellow" "$reset" "$f"
      elif [[ $tidy_rc -eq 0 ]]; then
        printf "%b[FIXED]%b     clang-tidy  %s\n" "$green" "$reset" "$f"
      else
        printf "%b[FAILED]%b    clang-tidy  %s (exit %d)\n" "$red" "$reset" "$f" "$tidy_rc"
        _eld_cpp_linter_print_failure_details "$tidy_out"
        failed=1
      fi
      rm -f "$tidy_out"
    done
  fi

  if [[ $failed -eq 0 ]]; then
    printf "%bcpp-linter fix PASSED%b\n" "$green" "$reset"
  else
    printf "%bcpp-linter fix FAILED%b\n" "$red" "$reset"
  fi
  return "$failed"
}
