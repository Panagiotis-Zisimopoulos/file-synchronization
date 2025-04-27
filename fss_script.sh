#!/bin/bash

flag1="$1"
path="$2"
flag2="$3"
cmd="$4"

if [ "$flag1" != "-p" ] || [ "$flag2" != "-c" ]; then
    echo "Usage: $0 -p <path> -c <command>"
    exit 1
fi

if [ "$cmd" = "purge" ]; then
    if [ -d "$path" ]; then
        rm -r "$path"
        echo "Deleting $path..."
    elif [ -f "$path" ]; then
        rm "$path"
        echo "Deleting $path..."
    else
        echo "File or directory doesnt exist"
        exit 0
    fi
    echo "Purge complete."
    exit 0
fi

lines=()
sources=() # saving already found sources 
while read -r line; do # -r to ignore \n
    lines+=("$line")
done < "$path" # passing the path as input

if [ "$cmd" = "listAll" ]; then
    for ((i=${#lines[@]}-1; i>=0; i--)); do # Going through the lines from the end to the start so that we get the last syncs first
        if [[ "${lines[$i]}" == *"]" ]]; then # check if line ends in "]"
            
            # using awk to break each line with custom seperator (when we spot [ or ])
            source=$(echo "${lines[$i]}" | awk -F'[][]' '{print $4}')
            target=$(echo "${lines[$i]}" | awk -F'[][]' '{print $6}')
            last_sync=$(echo "${lines[$i]}" | awk -F'[][]' '{print $2}')
            result=$(echo "${lines[$i]}" | awk -F'[][]' '{print $12}')
            found=false
            for source_dir in "${sources[@]}"; do
                if [[ "$source_dir" == "$source" ]]; then
                    found=true
                    break
                fi
            done
            if ! $found; then
                echo "$source -> $target [Last Sync: $last_sync] [$result]"
                sources+=($source)
            fi
        fi
    done
fi
if [ "$cmd" = "listMonitored" ]; then
    found=false
    for ((i=${#lines[@]}-1; i>=0; i--)); do
        if $found; then
            found=false
            #breaking [timestamp] Added directory: (source -> target)
            last_monitor=$(echo "${lines[$i]}" | awk -F'Added directory:' '{print $1}')
            pair=$(echo "${lines[$i]}" | awk -F' Added directory: ' '{print $2}')
            source=$(echo "$pair" | awk -F' -> ' '{print $1}') # breaking (source -> target)
            found2=false
            for source_dir in "${sources[@]}"; do 
                if [[ "$source_dir" == "$source" ]]; then
                    found2=true
                    break
                fi
            done
            if ! $found2; then
                last_monitor="${last_monitor#[}"
                echo "$pair [Last Sync: $last_monitor"
                sources+=($source)
            fi
        fi
        if echo "${lines[$i]}" | grep -q "Monitoring started"; then
            found=true
        fi
    done
fi
if [ "$cmd" = "listStopped" ]; then
    for ((i=${#lines[@]}-1; i>=0; i--)); do
        if echo "${lines[$i]}" | grep -q "Monitoring stopped for"; then
            last_monitor_stop=$(echo "${lines[$i]}" | awk -F' Monitoring stopped for ' '{print $1}')
            source=$(echo "${lines[$i]}" | awk -F' Monitoring stopped for ' '{print $2}')
            found=false
            for source_dir in "${sources[@]}"; do 
                if [[ "$source_dir" == "$source" ]]; then
                    found=true
                    break
                fi
            done
            if ! $found; then
                for ((j=${#lines[@]}-1; j>=0; j--)); do
                    if echo "${lines[$j]}" | grep -q "$source -> "; then
                        target=$(echo "${lines[$i]}" | awk -F"${source} -> " '{print $2}')
                    fi
                done
                last_monitor_stop="${last_monitor_stop#[}"
                echo "$source -> $target [Last Sync: $last_monitor_stop"
                sources+=($source)
            fi
        fi
    done
fi