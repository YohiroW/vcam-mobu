import type { HudState } from './protocol'
import { detectBrowserLanguage, enLabels } from '../ui/labels'

export function clampHudUiScale(scale: number) {
  if (!Number.isFinite(scale)) {
    return 1
  }
  return Math.round(Math.max(0.75, Math.min(1.5, scale)) * 100) / 100
}

export function initialState(): HudState {
  return {
    connection: {
      dccConnected: false,
      trackingActive: false,
      hasControl: false,
      clientCount: 0,
      viewerCount: 0,
      queuedCount: 0,
      controlPolicy: 'queue',
      streamFps: 0,
      poseHz: 0,
      cameraName: enLabels.empty,
      captureTransport: '',
      captureWidth: 0,
      captureHeight: 0,
    },
    camera: {
      focalLengthMm: 35,
      filmWidthMm: 24,
      filmHeightMm: 13.5,
      filmbackName: '16:9 Digital',
      fovDeg: (2 * Math.atan(12 / 35) * 180) / Math.PI,
      focusDistanceCm: 250,
      aperture: 2.8,
    },
    pose: { panDeg: 0, tiltDeg: 0, rollDeg: 0, positionCm: [0, 0, 0] },
    modifiers: {
      axisScale: [1, 1, 1],
      posCutoff: 0,
      rotCutoff: 0,
      killRoll: false,
      hold: false,
      holdLocked: false,
    },
    joysticks: {
      visible: true,
      flightMode: 'planar',
      moveSpeed: 1,
      lookSpeed: 1,
      invertPan: false,
      invertTilt: false,
    },
    transport: {
      isPlaying: false,
      isRecording: false,
      isLooping: false,
      currentFrame: 0,
      startFrame: 0,
      stopFrame: 300,
      fps: 24,
      timecode: '00:00:00:00',
      takeName: enLabels.empty,
    },
    takes: [],
    bookmarks: [],
    activeBookmarkId: null,
    viewfinder: {
      uiScale: 1,
      language: 'auto',
      resolvedLanguage: detectBrowserLanguage(),
      matteAspect: 'off',
      matteOpacity: 0.75,
      guide: 'off',
      reticle: 'brackets',
      tallyBorder: true,
    },
  }
}
