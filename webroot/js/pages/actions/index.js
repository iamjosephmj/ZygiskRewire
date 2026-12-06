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
}

/* INFO: Start/stop controls were removed — the monitor is controlled
   through root-shell commands now. This page is status-only. */
export async function load() {
  return;
}
