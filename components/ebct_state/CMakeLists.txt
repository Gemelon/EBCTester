# SPDX-FileCopyrightText: 2026 Thomas Stoll
# SPDX-License-Identifier: Apache-2.0
#
# Library: run-time state of the application in internal memory (eng_storage).

idf_component_register(
    SRCS "ebct_state.c"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES eng_storage
)
