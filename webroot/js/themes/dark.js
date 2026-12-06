/* INFO: Dark theme tokens. Every theme sets the full token set (see css/index.css). */
const rootCss = document.querySelector(':root')

const darkTokens = {
  '--background': '#121716',
  '--card': '#1A201F',
  '--border': '#2A3130',
  '--font': '#E4E9E7',
  '--desc': '#98A29E',
  '--icon': '#7F8985',
  '--accent': '#3FBFA9',
  '--accent-soft': 'rgb(63 191 169 / 16%)',
  '--on-accent': '#0B1512',
  '--status-ok': '#4CBB6A',
  '--status-partial': '#D4A72C',
  '--status-fail': '#E5534B',
  '--status-unknown': '#8A938F',
  '--button': '#262D2C',
  '--button-enabled': '#3FBFA9',
  '--switch-knob': '#9AA39F',
  '--desktop-navbar': '#1A201F',
  '--card-shadow': 'none'
}

export function setDark(chooseSet) {
  Object.entries(darkTokens).forEach(([token, value]) => rootCss.style.setProperty(token, value))

  if (chooseSet) setData('dark')
}

function setData(mode) {
  localStorage.setItem('/@@TAG@@/theme', mode)

  return mode
}
