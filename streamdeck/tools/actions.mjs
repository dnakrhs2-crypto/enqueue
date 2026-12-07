// Manifest, localization and release assets use the same action catalogue.
// dir: image folder when the id is a Windows device name (Git for Windows refuses an "aux" path segment).
export const actions = [
  { id: "mic", name: "action", tooltip: "tooltip", states: ["off", "on"] },
  { id: "fx", name: "fxAction", tooltip: "fxActionTooltip", states: ["off", "on"] },
  { id: "aux", dir: "aux-channel", name: "auxAction", tooltip: "auxActionTooltip", states: ["off", "on"] },
  { id: "all-mics", name: "allMics", tooltip: "allMicsTooltip", states: ["allOff", "allOn"] },
  { id: "mic-mute-group", name: "micMuteGroup", tooltip: "micMuteGroupTooltip", states: ["unmuteState", "muteState"] },
  { id: "fx-mute-group", name: "fxMuteGroup", tooltip: "fxMuteGroupTooltip", states: ["unmuteState", "muteState"] },
  { id: "mic-mute-all", name: "micMuteAll", tooltip: "micMuteAllTooltip", states: ["unmuteState", "muteState"] },
  { id: "fx-mute-all", name: "fxMuteAll", tooltip: "fxMuteAllTooltip", states: ["unmuteState", "muteState"] },
  { id: "plugin-group", name: "pluginGroup", tooltip: "pluginGroupTooltip", states: ["off", "on"] },
  { id: "plugin-group-master", name: "pluginGroupMaster", tooltip: "groupMasterNote", states: ["off", "on"] },
  { id: "plugin-group-all", name: "pluginGroupAll", tooltip: "pluginGroupAllTooltip", states: ["allOff", "allOn"] },
  { id: "plugin-window", name: "pluginWindow", tooltip: "pluginWindowTooltip", states: ["windowToggle"] },
  { id: "plugin-param", name: "pluginParam", tooltip: "pluginParamTooltip", states: ["pluginParam"] },
  { id: "plugin-param-dial", name: "pluginParamDial", tooltip: "pluginParamDialTooltip", states: ["pluginParamDial"], layout: "plugin-param", glyph: "plugin-param" },
  { id: "fx-send", name: "fxSend", tooltip: "fxSendTooltip", states: ["fxSend"], layout: "fx-send" },
  { id: "fx-send-step", name: "fxSendStep", tooltip: "fxSendStepTooltip", states: ["fxSendStep"] },
  { id: "status", name: "statusAction", tooltip: "statusTooltip", states: ["disconnected", "connected"] }
];
export const triggers = (strings, layout) => ({ Push: layout === "plugin-param" ? strings.paramDialNote : strings.pushTrigger,
  Rotate: layout === "plugin-param" ? strings.pluginParamDialTooltip : strings.rotateTrigger, Touch: strings.touchTrigger, LongTouch: strings.longTouchTrigger });
