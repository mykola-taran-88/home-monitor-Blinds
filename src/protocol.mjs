export const SCHEMA_VERSION = 1;
export const DEVICE_IDS = Object.freeze(['blind-01', 'blind-02', 'blind-03']);
const uuid = /^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/i;
const identifier = /^[a-z0-9][a-z0-9-]{0,39}$/;
const sources = new Set(['dashboard', 'telegram', 'schedule', 'local_group', 'service', 'voice']);
const common = ['schema_version', 'home_id', 'device_id', 'command_id', 'target_boot_id',
  'type', 'issued_at', 'expires_at', 'source', 'actor_ref', 'group_command_id',
  'origin_event_id', 'expected_config_revision'];
const fields = {
  open: [], close: [], stop: [], clear_fault: [], set_position: ['position_pct'],
  jog: ['direction', 'duration_ms', 'service_lease_id'],
  calibration_action: ['calibration_id', 'action', 'service_lease_id', 'direction', 'position_pct', 'confirmed', 'reference_only'],
};
const actions = new Set(['begin', 'jog_start', 'jog_stop', 'mark_closed', 'mark_open', 'measure_open_start',
  'measure_open_stop', 'measure_close_start', 'measure_close_stop', 'verify_target', 'verify_confirm', 'commit', 'abort']);
const error = code => ({ ok: false, code });
const object = x => x !== null && typeof x === 'object' && !Array.isArray(x);
const utc = x => typeof x === 'string' && /^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}(?:\.\d{1,3})?Z$/.test(x) &&
  Number.isFinite(Date.parse(x)) && new Date(x).toISOString().slice(0,19) === x.slice(0,19);
const isUuid = x => typeof x === 'string' && uuid.test(x);

export function topic(homeId, deviceId, suffix) {
  if (!identifier.test(homeId) || !identifier.test(deviceId) ||
      !['command','ack','state','event','availability','telemetry','config/set',
        'config/reported','service/lease'].includes(suffix)) throw new TypeError('Invalid MQTT topic');
  return `taron/v1/${homeId}/blinds/${deviceId}/${suffix}`;
}

export function parsePayload(raw) {
  if (typeof raw !== 'string') return error('PAYLOAD_INVALID');
  if (new TextEncoder().encode(raw).length > 4096) return error('PAYLOAD_TOO_LARGE');
  try { const value = JSON.parse(raw); return object(value) ? { ok: true, value } : error('PAYLOAD_INVALID'); }
  catch { return error('PAYLOAD_INVALID'); }
}

export function validateCommand(value, context) {
  if (!object(value)) return error('PAYLOAD_INVALID');
  if (value.schema_version !== 1) return error('SCHEMA_UNSUPPORTED');
  if (typeof value.type !== 'string' || !Object.hasOwn(fields, value.type)) return error('COMMAND_UNSUPPORTED');
  if (Object.keys(value).some(key => ![...common, ...fields[value.type]].includes(key))) return error('PAYLOAD_INVALID');
  if (value.home_id !== context.homeId || value.device_id !== context.deviceId) return error('WRONG_DEVICE');
  if (!isUuid(value.command_id) || !isUuid(value.target_boot_id)) return error('PAYLOAD_INVALID');
  if (value.target_boot_id !== context.bootId) return error('WRONG_BOOT');
  if (!sources.has(value.source) || typeof value.actor_ref !== 'string' ||
      value.actor_ref.length < 1 || value.actor_ref.length > 80) return error('PAYLOAD_INVALID');
  for (const key of ['group_command_id', 'origin_event_id']) {
    if (value[key] !== undefined && value[key] !== null && !isUuid(value[key])) return error('PAYLOAD_INVALID');
  }
  if (!utc(value.issued_at) || !utc(value.expires_at)) return error('PAYLOAD_INVALID');
  const issued = Date.parse(value.issued_at), expires = Date.parse(value.expires_at);
  if (expires <= issued || expires - issued > 30000) return error('PAYLOAD_INVALID');
  if (context.retained === true) return error('RETAINED_COMMAND');
  if (value.type === 'set_position' && (!Number.isInteger(value.position_pct) || value.position_pct < 0 || value.position_pct > 100)) return error('INVALID_POSITION');
  if (value.type === 'jog' && (!['up','down'].includes(value.direction) || !Number.isInteger(value.duration_ms) || value.duration_ms < 100 || value.duration_ms > 1000 || !isUuid(value.service_lease_id))) return error('PAYLOAD_INVALID');
  if (value.type === 'calibration_action' && (!actions.has(value.action) || !isUuid(value.calibration_id) || !isUuid(value.service_lease_id))) return error('PAYLOAD_INVALID');
  if (value.type === 'calibration_action' && value.action === 'jog_start' && !['up','down'].includes(value.direction)) return error('PAYLOAD_INVALID');
  if (value.type === 'calibration_action' && value.action === 'verify_target' && ![0,25,50,75,100].includes(value.position_pct)) return error('INVALID_POSITION');
  if (value.type === 'calibration_action' && value.action === 'verify_confirm' && value.confirmed !== true) return error('PAYLOAD_INVALID');
  if (value.type === 'calibration_action' && value.reference_only !== undefined && typeof value.reference_only !== 'boolean') return error('PAYLOAD_INVALID');
  // STOP is still structurally authenticated and boot-scoped, but clock loss,
  // stale calibration/config and an expired time window must never block it.
  if (value.type !== 'stop') {
    if (!context.clockValid || !Number.isFinite(context.utcMs)) return error('CLOCK_UNSYNCED');
    if (issued > context.utcMs + 2000) return error('ISSUED_IN_FUTURE');
    if (expires <= context.utcMs) return error('EXPIRED');
    if (!Number.isInteger(value.expected_config_revision) || value.expected_config_revision !== context.configRevision) return error('CONFIG_REVISION_MISMATCH');
  }
  return { ok: true, value };
}

// Stable serialization makes property order irrelevant to idempotency.
export function canonical(value) {
  if (Array.isArray(value)) return `[${value.map(canonical).join(',')}]`;
  if (object(value)) return `{${Object.keys(value).sort().map(k => `${JSON.stringify(k)}:${canonical(value[k])}`).join(',')}}`;
  return JSON.stringify(value);
}

export class CommandLedger {
  constructor({ capacity = 128, retentionMs = 120000 } = {}) {
    if (!Number.isInteger(capacity) || capacity < 1 || retentionMs < 120000) throw new TypeError('Invalid ledger limits');
    this.capacity = capacity; this.retentionMs = retentionMs; this.entries = new Map();
  }
  reserve(command, monotonicMs) {
    for (const [id, entry] of this.entries) if (monotonicMs - entry.at >= this.retentionMs && entry.terminal) this.entries.delete(id);
    const key = command.command_id, body = canonical(command), entry = this.entries.get(key);
    if (entry) return entry.body === body ? { ok: true, duplicate: true, ack: entry.ack } : error('COMMAND_ID_CONFLICT');
    if (this.entries.size >= this.capacity) {
      // Repeating stop is harmless; never let a full movement ledger deny stop.
      return command.type === 'stop' ? { ok: true, duplicate: false, untrackedStop: true } : error('RATE_LIMITED');
    }
    this.entries.set(key, { body, at: monotonicMs, terminal: false, ack: null });
    return { ok: true, duplicate: false };
  }
  acknowledge(id, ack, terminal = false) {
    const entry = this.entries.get(id);
    if (!entry || entry.terminal) return false;
    entry.ack = ack; entry.terminal = terminal;
    return true;
  }
}

export class ServiceLease {
  constructor(id, bootId, at) { this.id = id; this.bootId = bootId; this.at = at; this.seq = 0; this.active = true; }
  renew(message, now) {
    if (!this.active || now - this.at >= 750 || message.service_lease_id !== this.id ||
        message.target_boot_id !== this.bootId || message.valid_for_ms !== 750 ||
        !Number.isSafeInteger(message.lease_seq) || message.lease_seq <= this.seq) return false;
    this.seq = message.lease_seq; this.at = now; return true;
  }
  expired(now) { return !this.active || now - this.at >= 750; }
  stop() { this.active = false; }
}
