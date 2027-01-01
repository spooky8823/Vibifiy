#!/bin/sh
# Linux packages ship a self-contained build that uses the Qt web view.
export PYWEBVIEW_GUI=qt
exec /opt/vibipass/VibiPass "$@"