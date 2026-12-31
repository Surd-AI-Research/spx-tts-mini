'use strict';

// An explicit link can preview either language without overwriting a saved choice.
const spxLanguage = (() => {
  const key = 'spx-tts-mini-lang';
  const valid = value => value === 'en' || value === 'zh';
  function save(language) {
    try { localStorage.setItem(key, language); } catch {}
  }
  function initialLanguage() {
    const requested = new URLSearchParams(location.search).get('lang');
    if (valid(requested)) return requested;
    try {
      const saved = localStorage.getItem(key);
      if (valid(saved)) return saved;
    } catch {}
    const primary = navigator.languages?.[0] || navigator.language || '';
    const language = /^zh(?:[-_]|$)/i.test(primary) ? 'zh' : 'en';
    save(language);
    return language;
  }

  let language = initialLanguage();
  function bind(translate) {
    const buttons = document.querySelectorAll('#language [data-lang]');
    function render() {
      for (const button of buttons) {
        button.setAttribute('aria-pressed', button.dataset.lang === language);
      }
      translate(language);
    }
    for (const button of buttons) {
      button.addEventListener('click', () => {
        language = button.dataset.lang;
        save(language);
        const url = new URL(location.href);
        if (url.searchParams.has('lang')) {
          url.searchParams.set('lang', language);
          history.replaceState(null, '', url);
        }
        render();
      });
    }
    render();
  }

  return {current: () => language, bind};
})();
