import { exec, toast } from '../../kernelsu.js'

import { whichCurrentPage } from '../navbar.js'
import { getStrings } from '../pageLoader.js'

/* INFO: Module ids come from directory names; they end up in a shell command and a path,
         so only plain directory names are accepted. */
const moduleIdPattern = /^[A-Za-z0-9._-]+$/

function _isSaneModuleId(moduleId) {
  return typeof moduleId === 'string' && moduleId.length > 0 && moduleIdPattern.test(moduleId) && !moduleId.startsWith('.')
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

async function _getModuleNames(modules) {
  /* INFO: Defensive second gate: the same id check as at collection time */
  const listed = modules.filter((mod) => _isSaneModuleId(mod.id))

  const fullCommand = listed.map((mod) => {
    const propPath = `/data/adb/modules/${mod.id}/module.prop`

    return `printf % ; if test -f "${propPath}"; then /system/bin/grep '^name=' "${propPath}" | /system/bin/cut -d '=' -f 2- 2>/dev/null || true; else true; fi ; printf "\\n"`
  }).join(' ; ')

  const result = await exec(fullCommand)
  if (result.errno !== 0) {
    toast('Failed to retrieve module list names')

    return []
  }

  /* INFO: Output is one blank-line separated record per listed module, in order */
  const names = result.stdout.split('\n\n')

  return listed.map((mod, i) => ({ module: mod, name: (names[i] || '').trim() }))
}

/* INFO: Built with createElement/textContent: module names are read from other
         modules' module.prop and must never be parsed as markup. */
function _buildModuleCard(module, strings) {
  const card = document.createElement('div')
  card.className = 'card module_card'

  const name = document.createElement('div')
  name.className = 'dimc card_title module_name'
  name.textContent = module.name || module.id

  const arch = document.createElement('div')
  arch.className = 'dimc desc module_arch'
  arch.textContent = `${strings.arch}${module.bitsUsed.join(' / ')}`

  card.append(name, arch)

  return card
}

let renderedCards = []

async function _updateDynamicElement() {
  const ModState = await _getModState()
  const all_modules = []
  const strings = await getStrings(whichCurrentPage())

  if (ModState && ModState.@@CP_BASE@@_st) Object.keys(ModState.@@CP_BASE@@_st).forEach((daemon_bit) => {
    const daemon = ModState.@@CP_BASE@@_st[daemon_bit]

    if (daemon.modules && daemon.modules.length > 0) {
      daemon.modules.forEach((module_id) => {
        /* INFO: Skip nonsensical ids (they are never used in a shell command or a path) */
        if (!_isSaneModuleId(module_id)) return

        const module = all_modules.find((mod) => mod.id === module_id)
        if (module) {
          module.bitsUsed.push(daemon_bit)
        } else {
          all_modules.push({
            id: module_id,
            name: null,
            bitsUsed: [ daemon_bit ]
          })
        }
      })
    }
  })

  /* INFO: Rebuild the list on every refresh */
  renderedCards.forEach((card) => card.remove())
  renderedCards = []

  const modules_list = document.getElementById('modules_list')
  const not_available = document.getElementById('modules_list_not_available')
  not_available.textContent = strings.notAvailable
  not_available.hidden = all_modules.length !== 0

  if (all_modules.length === 0) return

  const module_names = await _getModuleNames(all_modules)
  module_names.forEach((entry) => { entry.module.name = entry.name || null })

  all_modules.forEach((module) => {
    const card = _buildModuleCard(module, strings)
    modules_list.append(card)
    renderedCards.push(card)
  })
}

export async function loadOnce() {

}

export async function loadOnceView() {
  _updateDynamicElement()
}

export async function onceViewAfterUpdate() {
  _updateDynamicElement()
}

export async function load() {

}
