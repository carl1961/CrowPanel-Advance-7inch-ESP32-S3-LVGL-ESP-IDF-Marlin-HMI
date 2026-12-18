#!/usr/bin/env python3
"""
Find unused action_ functions in an EEZ Studio / ESP-IDF project.
Usage: python find_unused_actions.py
"""

import os
import re

PROJECT_DIR = "."          # change if needed
ACTIONS_FILE = "main/actions.c"

def find_action_functions(filepath):
    """Return a set of action_ function names defined in actions.c"""
    actions = set()
    pattern = re.compile(r'void\s+(action_\w+)\s*\(')
    try:
        with open(filepath, "r", encoding="utf-8", errors="ignore") as f:
            for line in f:
                m = pattern.search(line)
                if m:
                    actions.add(m.group(1))
    except FileNotFoundError:
        print(f"Could not open {filepath}")
    return actions

def search_references(action_name, search_dirs):
    """Return True if the action name appears in any file except actions.c"""
    for root, _, files in os.walk(search_dirs):
        for fname in files:
            if fname.endswith((".c", ".h", ".cpp")) and "actions.c" not in fname:
                path = os.path.join(root, fname)
                try:
                    with open(path, "r", encoding="utf-8", errors="ignore") as f:
                        if action_name in f.read():
                            return True
                except:
                    pass
    return False

def main():
    actions = find_action_functions(ACTIONS_FILE)
    if not actions:
        print("No action_ functions found.")
        return

    print(f"Found {len(actions)} action functions.\n")
    unused = []

    for action in sorted(actions):
        if not search_references(action, PROJECT_DIR):
            unused.append(action)

    if unused:
        print("Unused actions (safe to remove):")
        for a in unused:
            print(f"  {a}")
    else:
        print("All actions are referenced somewhere.")

if __name__ == "__main__":
    main()