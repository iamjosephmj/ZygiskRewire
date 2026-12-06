import { exec, toast } from '../../../../kernelsu.js'

import { loadPage, setLanguage, reloadPage } from '../../../pageLoader.js'

let availableLanguages = [ -1 /* INFO: To tell we haven't checked yet */ ]

async function _getLanguageData(lang_file) {
  return fetch(`lang/${lang_file}`)
    .then((response) => response.json())
    .then((data) => {
      return data
    })
    .catch(() => false)
}

export async function loadOnce() {
  const langListCmd = await exec('/system/bin/ls /data/adb/modules/@@MOD_ID@@/webroot/lang')
  if (langListCmd.errno !== 0) {
    toast('Error getting language list!')

    return;
  }

  const langList = langListCmd.stdout.split('\n')
  if (langList.length === 0) {
    toast('No languages found!')

    return;
  }

  availableLanguages = langList
}

export async function loadOnceView() {
  const lang_list_buf = []
  for (let i = 0; i < availableLanguages.length; i++) {
    const langCode = availableLanguages[i]
    const langData = await _getLanguageData(langCode)

    lang_list_buf.push(`
      <div lang-data="${langCode}" class="card card_animation language_card">
        <div lang-data="${langCode}" class="dimc card_title">${langData.langName}</div>
      </div>
    `)
  }

  document.getElementById('lang_list').innerHTML = lang_list_buf.join('')
}

export async function onceViewAfterUpdate() {

}

export async function load() {
  document.addEventListener('click', async function langButtonListener(event) {
    const getLangLocate = event.target.getAttribute('lang-data')
    const main_html = document.getElementById('main_html')
    if (!getLangLocate || typeof getLangLocate !== 'string') return

    document.removeEventListener('click', langButtonListener)

    /* INFO: Strip .json from the end of the filename */
    setLanguage(getLangLocate.replace('.json', ''))

    if (getLangLocate.includes('ar_')) main_html.setAttribute('dir', 'rtl')
    else main_html.setAttribute('dir', 'ltr')

    loadPage('settings')

    reloadPage()
  }, false)
}
