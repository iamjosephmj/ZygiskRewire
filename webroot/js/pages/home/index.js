import { exec, toast } from '../../kernelsu.js'

import { whichCurrentPage } from '../navbar.js'
import { getStrings } from '../pageLoader.js'

/* INFO: Working-state model: zygotes reported injected vs. zygotes expected from the state file */
const stateModel = {
  actuallyWorking: 0,
  expectedWorking: 0
}

/* INFO: One row per zygote bit the state file may report */
const zygoteRows = [
  { bit: '64', row: 'zygote64', icon: 'zygote64_icon', status: 'zygote64_status' },
  { bit: '32', row: 'zygote32', icon: 'zygote32_icon', status: 'zygote32_status' }
]

const statusTones = ['status_ok', 'status_partial', 'status_fail', 'status_unknown']

function _setStatusDot(element, tone) {
  element.classList.remove(...statusTones)
  element.classList.add(`status_${tone}`)
}

async function _getModState() {
  let stateCmd = await exec('/system/bin/cat @@TMP_PATH@@/@@STATE_NAME@@')
  if (stateCmd.errno !== 0) {
    toast('Error getting state!')

    return;
  }

  try {
    const ModState = JSON.parse(stateCmd.stdout)
    return ModState
  } catch {
    return null;
  }
}

async function _getVersion() {
  let moduleProp = await exec('cat /data/adb/modules/@@MOD_ID@@/module.prop')
  if (moduleProp.errno !== 0) {
    toast('Error getting state!')

    return;
  }

  let version = '???'
  moduleProp.stdout.split('\n').forEach((line) => {
    if (line.startsWith('version=')) version = line.split('=')[1]
  })

  return version
}

async function _getKernelString() {
  const unameCmd = await exec('/system/bin/uname -r')
  if (unameCmd.errno !== 0) {
    toast('Error getting kernel version!')
    return '???'
  }

  if (unameCmd.stdout && unameCmd.stdout.length !== 0) {
    return unameCmd.stdout.trim()
  } else {
    return '???'
  }
}

async function _getAndroidVersion() {
  const androidVersionCmd = await exec('/system/bin/getprop ro.build.version.release')
  if (androidVersionCmd.errno !== 0) {
    toast('Error getting android version!')
    return '???'
  }

  if (androidVersionCmd.stdout && androidVersionCmd.stdout.trim().length !== 0) {
    return androidVersionCmd.stdout.trim()
  } else {
    return '???'
  }
}

async function _updateDynamicElement(ModState, strings) {
  const module_state = document.getElementById('module_state')
  const module_state_icon = document.getElementById('module_state_icon')
  const zygote_section = document.getElementById('zygote_section')

  /* INFO: Rows stay hidden unless the state file reports that zygote */
  zygoteRows.forEach((entry) => {
    document.getElementById(entry.row).style.display = 'none'
    document.getElementById(entry.status).textContent = strings.info.zygote.unknown
    _setStatusDot(document.getElementById(entry.icon), 'unknown')
  })

  if (ModState == null) {
    module_state.textContent = strings.unknown
    _setStatusDot(module_state_icon, 'unknown')
    zygote_section.style.display = 'none'
    /* INFO: This hides the throbber screen */
    loading_screen.style.display = 'none'
    return;
  }

  /* INFO: Check the zygote map before indexing it */
  const zygotes = ModState.zygote !== undefined ? ModState.zygote : null

  stateModel.expectedWorking = 0
  stateModel.actuallyWorking = 0

  /* INFO: A previous run may have hidden the section; show it again before filling the rows */
  zygote_section.style.display = ''

  zygoteRows.forEach((entry) => {
    /* INFO: An absent bit means "not expected": the row stays hidden */
    if (zygotes === null || zygotes[entry.bit] === undefined) return

    stateModel.expectedWorking++

    const row = document.getElementById(entry.row)
    const status = document.getElementById(entry.status)
    const icon = document.getElementById(entry.icon)

    /* INFO: The markup starts with the hidden attribute; drop it with the inline hide */
    row.hidden = false
    row.style.display = ''

    switch (String(zygotes[entry.bit])) {
      case '1': {
        status.textContent = strings.info.zygote.injected
        _setStatusDot(icon, 'ok')

        stateModel.actuallyWorking++

        break
      }
      case '0':
        status.textContent = strings.info.zygote.notInjected
        _setStatusDot(icon, 'fail')
        break
      default:
        status.textContent = strings.info.zygote.unknown
        _setStatusDot(icon, 'unknown')
    }
  })

  if (stateModel.expectedWorking === 0 || stateModel.actuallyWorking === 0) {
    module_state.textContent = strings.status.notWorking
    _setStatusDot(module_state_icon, 'fail')
    zygote_section.style.display = 'none'
  } else if (stateModel.expectedWorking === stateModel.actuallyWorking) {
    module_state.textContent = strings.status.ok
    _setStatusDot(module_state_icon, 'ok')
  } else {
    module_state.textContent = strings.status.partially
    _setStatusDot(module_state_icon, 'partial')
  }
}

export async function loadOnce() {

}

export async function loadOnceView() {
  document.getElementById('version_code').textContent = await _getVersion()

  document.getElementById('kernel_version_div').textContent = await _getKernelString()
  document.getElementById('android_version_div').textContent = await _getAndroidVersion()

  const ModState = await _getModState()
  const strings = await getStrings(whichCurrentPage())

  /* INFO: The root implementation name comes from the state file as-is ('Multiple' included) */
  const root_impl = ModState && ModState.root ? ModState.root : strings.unknown

  document.getElementById('root_impl').textContent = root_impl

  await _updateDynamicElement(ModState, strings)

  /* INFO: This hides the throbber screen */
  loading_screen.style.display = 'none'
}

export async function onceViewAfterUpdate() {
  const ModState = await _getModState()
  const strings = await getStrings(whichCurrentPage())
  await _updateDynamicElement(ModState, strings)
}

export async function load() {

}
