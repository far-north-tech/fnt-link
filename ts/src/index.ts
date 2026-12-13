// fnt-link host library. Web Serial helpers are in "@far-north-tech/fnt-link/web-serial".

export * from "./constants.js";
export { crc32 } from "./crc32.js";
export { encodeFrame, FrameReceiver, bodySize, type FrameEvents } from "./frame.js";
export { buildPacket, checkPacket, type Packet } from "./packet.js";
export {
  parseIdentify,
  parseEntries,
  decodeText,
  isCompatible,
  IdentifyError,
  type DeviceInfo,
} from "./identify.js";
export {
  LinkClient,
  LinkError,
  type ClientOptions,
  type LinkErrorKind,
  type Response,
  type Transport,
  type UpdateOptions,
  type UpdateStatus,
} from "./client.js";
