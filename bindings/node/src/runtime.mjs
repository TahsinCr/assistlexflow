import { native } from './_addon.mjs';

export function version() {
  return native.version();
}

export function abiVersion() {
  return native.abiVersion();
}

export function hardwareProfile() {
  return native.hardwareProfile();
}
