# Inverted Index Architecture

An inverted index maps every unique normalized term to a posting list of document IDs and token positions.

Storing token positions inside each posting enables exact phrase search (for example, `"inverted index"`), proximity matching, and fast boolean filtering with negation (`-term`) and prefix expansion (`pref*`).
