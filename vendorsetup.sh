#!/bin/bash

# Apply patches to source
./device/samsung/sm8550-common/apply-patches.sh

# Clone or update a repository if its remote HEAD changes
update_repo() {
    local NAME="$1"
    local BRANCH="$2"
    local URL="$3"
    local DIR="$4"

    echo "Checking $NAME..."

    # Get latest remote commit
    REMOTE_COMMIT=$(git ls-remote "$URL" "refs/heads/$BRANCH" | awk '{print $1}')

    if [ -z "$REMOTE_COMMIT" ]; then
        echo "ERROR: Failed to get remote commit for $NAME"
        return 1
    fi

    # Get currently installed commit
    if [ -d "$DIR/.git" ]; then
        LOCAL_COMMIT=$(git -C "$DIR" rev-parse HEAD)
    else
        LOCAL_COMMIT=""
    fi

    # Compare commits
    if [ "$REMOTE_COMMIT" != "$LOCAL_COMMIT" ]; then
        echo "$NAME: New commit detected!"
        echo "Remote: $REMOTE_COMMIT"
        echo "Local:  ${LOCAL_COMMIT:-Not installed}"

        rm -rf "$DIR"

        git clone -b "$BRANCH" --depth=1 "$URL" "$DIR"

        echo "$NAME: Updated successfully."
    else
        echo "$NAME: Already up to date."
    fi
}

# Replace ImsMedia
update_repo \
    "ImsMedia" "evox-cnb" "https://github.com/samsung-sm8550-cola2261/ImsMedia" "packages/modules/ImsMedia"

# Replace ImsStack
update_repo \
    "ImsStack" "evox-cnb" "https://github.com/samsung-sm8550-cola2261/ImsStack" "packages/modules/ImsStack"
