#!/usr/bin/env bash

if [ -z "$1" ]; then
    echo "USAGE: $0 [ioc-pvSave-perftest ioc-pvSave-test]"
    exit 1
fi

IOC="$1"

cd "$(dirname "${BASH_SOURCE[0]}")/iocBoot/${IOC}"

if [ -z "$DEBUGGER" ]; then
	./st.cmd
else
	prog=$(head -n 1 ./st.cmd | sed 's/#!//g')
	$DEBUGGER $prog ./st.cmd
fi
