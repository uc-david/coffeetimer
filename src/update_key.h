// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 uc-david
/**
 * @file update_key.h
 * @brief Öffentlicher Schlüssel, mit dem das Gerät Online-Updates prüft (erzeugt mit tools/release.py --init-key).
 *
 * Wer eine eigene Variante verteilt, erzeugt ein eigenes Schlüsselpaar und passt die Adresse in fw_update.cpp an.
 */
#pragma once

constexpr const char* kUpdateKey =
    "-----BEGIN PUBLIC KEY-----\n"
    "MFkwEwYHKoZIzj0CAQYIKoZIzj0DAQcDQgAESNS9EGA+pSNV4ol1EICp37R7JcPZ\n"
    "bZzP6tiD9M3iH84jUio53llk8vIntbJlzovXBEtAKrvoOVM5NFo9Dk38/A==\n"
    "-----END PUBLIC KEY-----\n";
