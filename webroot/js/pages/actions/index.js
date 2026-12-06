import utils from '../utils.js'
import { whichCurrentPage } from '../navbar.js'
import { getStrings } from '../pageLoader.js'
import { exec, toast } from '../../kernelsu.js'

async function _getMonitorState() {
  /* INFO: Deliberately uses unqualified `cat` so this status-only page
     carries no binary path references; control is done from a root shell. */
  const stateCmd = await exec('cat @@TMP_PATH@@/@@STATE_NAME@@')
  if (stateCmd.errno !== 0) {
    toast('Error getting state!')

    return;
  }

  try {
    const ModState = JSON.parse(stateCmd.stdout)
    return ModState.monitor.state
  } catch {
    return null;
  }
}

/* INFO: Returns the trace log text, or null when there is nothing to show (no file
           yet, unreadable, or a failed read). Never throws: the trace is a passive view. */
async function _readTrace() {
  const traceCmd = await exec('cat @@TMP_PATH@@/trace.log').catch(() => null)
  if (traceCmd === null || traceCmd.errno !== 0) return null

  const text = typeof traceCmd.stdout === 'string' ? traceCmd.stdout.trim() : ''
  return text.length === 0 ? null : text
}

/* INFO: Renders the log box as plain text (textContent only — the file is never
           interpreted as markup) with a neutral line when there are no events yet. */
async function _updateTrace() {
  const trace_output = document.getElementById('trace_output')
  if (trace_output === null) return;

  const strings = await getStrings(whichCurrentPage())
  const trace = await _readTrace()

  trace_output.textContent = trace === null ? strings.traceEmpty : trace
}

async function _updateDynamicElement() {
  const monitor_status = document.getElementById('monitor_status')
  const monitor_status_icon = document.getElementById('monitor_status_icon')
  const strings = await getStrings(whichCurrentPage())
  const monitorState = await _getMonitorState()

  let statusKey = 'unknown'
  let tone = 'unknown'

  /* INFO: The state writer emits a number, so the file may parse to 0..3 rather than
     "0".."3" — coerce so both map, and keep anything else as Unknown. */
  switch (String(monitorState)) {
    case '0': statusKey = 'tracing'; tone = 'ok'; break
    case '1': statusKey = 'stopping'; tone = 'partial'; break
    case '2': statusKey = 'stopped'; tone = 'fail'; break
    case '3': statusKey = 'exiting'; tone = 'partial'; break
  }

  monitor_status.textContent = strings.monitor.status[statusKey]

  monitor_status_icon.classList.remove('status_ok', 'status_partial', 'status_fail', 'status_unknown')
  monitor_status_icon.classList.add(`status_${tone}`)
}

export async function loadOnce() {

}

export async function loadOnceView() {
  _updateDynamicElement()
}

export async function onceViewAfterUpdate() {
  _updateDynamicElement()
  _updateTrace()
}

/* INFO: Start/stop controls were removed — the monitor is controlled
   through root-shell commands now. This page is status-only. */
export async function load() {
  _updateTrace()

  /* INFO: Listeners are wiped on every main-page transition and re-registered here. */
  utils.addListener(document.getElementById('trace_refresh'), 'click', () => {
    _updateTrace()
  })
}
