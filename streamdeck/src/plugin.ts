import streamDeck from "@elgato/streamdeck";
import { MicrophoneAction } from "./actions/mic.js";
import { FxAction } from "./actions/fx.js";
import { AuxAction } from "./actions/aux-channel.js";
import { AllMicrophonesAction } from "./actions/all-mics.js";
import { MicrophoneMuteGroupAction } from "./actions/mic-mute-group.js";
import { FxMuteGroupAction } from "./actions/fx-mute-group.js";
import { MicrophoneMuteAllAction } from "./actions/mic-mute-all.js";
import { FxMuteAllAction } from "./actions/fx-mute-all.js";
import { PluginGroupAction } from "./actions/plugin-group.js";
import { MasterPluginGroupAction } from "./actions/plugin-group-master.js";
import { PluginGroupEverywhereAction } from "./actions/plugin-group-all.js";
import { PluginWindowAction } from "./actions/plugin-window.js";
import { PluginParamAction, PluginParamDialAction } from "./actions/plugin-param.js";
import { PluginParamWatch } from "./livemix/plugin-params.js";
import { FxSendAction } from "./actions/fx-send.js";
import { FxSendStepAction } from "./actions/fx-send-step.js";
import { StatusAction } from "./actions/status.js";
import { LiveMixConnection } from "./livemix/connection.js";
import { CommandQueue } from "./livemix/command-queue.js";
import { languageOf } from "./ui/i18n.js";

streamDeck.logger.setLevel("info");
const connection = new LiveMixConnection();
const queue = new CommandQueue(connection);
const language = languageOf(streamDeck.info.application.language);
const paramWatch = new PluginParamWatch(connection);
for (const Action of [PluginParamAction, PluginParamDialAction]) streamDeck.actions.registerAction(new Action(connection, queue, language, paramWatch));
for (const Action of [MicrophoneAction, FxAction, AuxAction, AllMicrophonesAction, MicrophoneMuteGroupAction, FxMuteGroupAction, MicrophoneMuteAllAction, FxMuteAllAction, PluginGroupAction, PluginGroupEverywhereAction, MasterPluginGroupAction, PluginWindowAction, FxSendAction, FxSendStepAction, StatusAction]) {
  streamDeck.actions.registerAction(new Action(connection, queue, language));
}
let lastFailure = -Infinity;
connection.on("disconnect", () => {
  if (Date.now() - lastFailure >= 30000) { lastFailure = Date.now(); streamDeck.logger.info("LiveMix control connection closed; awaiting discovery."); }
});
function stop(): void { queue.dispose(); connection.stop(); }
process.once("SIGTERM", () => { stop(); process.exit(0); });
process.once("SIGINT", () => { stop(); process.exit(0); });
process.once("exit", stop);
await streamDeck.connect();
connection.start();
