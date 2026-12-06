/* INFO: Light theme tokens. Every theme sets the full token set (see css/index.css). */
const rootCss = document.querySelector(':root')

const lightTokens = {
  '--background': '#F2F4F3',
  '--card': '#FFFFFF',
  '--border': '#E2E6E4',
  '--font': '#1B201E',
  '--desc': '#5C6562',
  '--icon': '#6F7875',
  '--accent': '#0E8A78',
  '--accent-soft': 'rgb(14 138 120 / 12%)',
  '--on-accent': '#FFFFFF',
  '--status-ok': '#2F7D46',
  '--status-partial': '#9A7A16',
  '--status-fail': '#B3362F',
  '--status-unknown': '#6F7875',
  '--button': '#DDE2E0',
  '--button-enabled': '#0E8A78',
  '--switch-knob': '#7A827F',
  '--desktop-navbar': '#FFFFFF',
  '--card-shadow': '0 1px 2px rgb(16 24 22 / 6%)'
}

export function setLight(chooseSet) {
  Object.entries(lightTokens).forEach(([token, value]) => rootCss.style.setProperty(token, value))

  if (chooseSet) setData('light')
}

function setData(mode) {
  localStorage.setItem('/@@TAG@@/theme', mode)

  return mode
}
