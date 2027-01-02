# SPDX-License-Identifier: BSD-2-Clause
# Copyright (c) 2026 The GRAPHYX Authors
# shellcheck shell=bash
#
# The flags for the service's core and for CoreAudio's, in $sound_flags, for the scripts that
# source this file. $root is the top of the tree.
sound_flags=(-Wno-multichar -I"$root/Tests/host/coreaudio/stand-in"
	-I"$root/Frameworks/CoreAudio/include" -I"$root/Frameworks/CoreAudioTypes/include"
	-I"$root/Services/coreaudiod/src/core" -I"$root/Tests/host/coreaudiod_hub")
